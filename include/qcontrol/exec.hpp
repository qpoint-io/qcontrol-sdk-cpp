/**
 * @file qcontrol/exec.hpp
 * @brief Exec events, actions, and per-process sessions for the C++ plugin SDK.
 *
 * Events borrow the host record for one callback. Actions are values the
 * callback returns; the trampoline copies them into the C result. A session
 * stores the user object and the owned argv, env, and transform bytes until
 * the child exits.
 */
#ifndef QCONTROL_EXEC_HPP
#define QCONTROL_EXEC_HPP

#include <qcontrol/exec.h>

#include "buffer.hpp"
#include "bytes.hpp"
#include "file.hpp"
#include "process.hpp"

extern "C" qcontrol_exec_action_t qcontrol_cpp_exec_stdin_transform(void* state, qcontrol_exec_ctx_t* ctx,
                                                                   qcontrol_buffer_t* buf);
extern "C" qcontrol_exec_action_t qcontrol_cpp_exec_stdout_transform(void* state, qcontrol_exec_ctx_t* ctx,
                                                                    qcontrol_buffer_t* buf);
extern "C" qcontrol_exec_action_t qcontrol_cpp_exec_stderr_transform(void* state, qcontrol_exec_ctx_t* ctx,
                                                                    qcontrol_buffer_t* buf);
extern "C" void qcontrol_cpp_exec_exit_release(void* state, qcontrol_exec_exit_event_t* event);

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

class ExecContext;
class ExecResult;
class ExecRwConfig;
class ExecSession;

/**
 * Counted list of C strings from an exec event.
 * The ABI records each argument and environment entry as a pointer, plus
 * `argc` or `envc`. It does not record a byte length for each entry, so a
 * view stops at the first NUL. Entries past the count are not read.
 */
class ExecStringList {
public:
    ExecStringList() = default;

    ExecStringList(const char* const* items, std::size_t count) noexcept
        : items_(items), count_(items == nullptr ? 0 : count) {}

    std::size_t size() const noexcept { return count_; }
    bool empty() const noexcept { return count_ == 0; }

    /** One entry. An index past the count, or a null pointer, is empty. */
    std::string_view operator[](std::size_t index) const {
        if (items_ == nullptr || index >= count_ || items_[index] == nullptr) {
            return {};
        }
        return std::string_view(items_[index]);
    }

    /** Walks the counted pointers. A copy of the iterator still borrows the host array. */
    class iterator {
    public:
        using difference_type = std::ptrdiff_t;
        using value_type = std::string_view;
        using pointer = void;
        using reference = std::string_view;
        using iterator_category = std::forward_iterator_tag;

        iterator() = default;
        iterator(const ExecStringList* list, std::size_t index) noexcept : list_(list), index_(index) {}

        std::string_view operator*() const { return (*list_)[index_]; }
        iterator& operator++() {
            ++index_;
            return *this;
        }
        bool operator==(const iterator& other) const noexcept { return index_ == other.index_; }
        bool operator!=(const iterator& other) const noexcept { return index_ != other.index_; }

    private:
        const ExecStringList* list_ = nullptr;
        std::size_t index_ = 0;
    };

    iterator begin() const { return iterator(this, 0); }
    iterator end() const { return iterator(this, count_); }

private:
    const char* const* items_ = nullptr;
    std::size_t count_ = 0;
};

/** Borrowed view of one host exec record. */
class ExecEvent {
public:
    explicit ExecEvent(qcontrol_exec_event_t* event) noexcept : event_(event) {}

    /** Path bytes at the host length. A missing path is empty. */
    std::string_view path() const {
        if (event_ == nullptr) {
            return {};
        }
        return borrowed_text(event_->path, event_->path_len);
    }

    /**
     * `path()` when those bytes are UTF-8.
     * Invalid UTF-8 leaves `path()` unchanged and makes this empty.
     */
    std::optional<std::string_view> path_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->path, event_->path_len);
    }

    std::size_t argc() const { return event_ == nullptr ? 0 : event_->argc; }

    /** Arguments, `argc` of them. Bytes after the first NUL in an entry are not part of it. */
    ExecStringList argv() const {
        if (event_ == nullptr) {
            return {};
        }
        return ExecStringList(event_->argv, event_->argc);
    }

    std::size_t envc() const { return event_ == nullptr ? 0 : event_->envc; }

    /** Environment entries, `envc` of them. Same C-string rule as `argv()`. */
    ExecStringList envp() const {
        if (event_ == nullptr) {
            return {};
        }
        return ExecStringList(event_->envp, event_->envc);
    }

    /** Working directory at the host length. Absent cwd is empty. */
    std::string_view cwd() const {
        if (event_ == nullptr) {
            return {};
        }
        return borrowed_text(event_->cwd, event_->cwd_len);
    }

    /** `cwd()` when those bytes are UTF-8. Invalid UTF-8 is empty. */
    std::optional<std::string_view> cwd_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->cwd, event_->cwd_len);
    }

private:
    qcontrol_exec_event_t* event_;
};

/** Bytes the process is about to write to the child. */
class StdinEvent {
public:
    explicit StdinEvent(qcontrol_exec_stdin_event_t* event) noexcept : event_(event) {}

    std::int32_t pid() const { return event_ == nullptr ? -1 : detail::saturate_i32(static_cast<std::int64_t>(event_->pid)); }

    std::size_t count() const { return event_ == nullptr ? 0 : event_->count; }

    /** The requested bytes. An empty buffer is an empty span. */
    std::span<const std::byte> data() const {
        if (event_ == nullptr || event_->buf == nullptr || event_->count == 0) {
            return {};
        }
        return {static_cast<const std::byte*>(event_->buf), event_->count};
    }

private:
    qcontrol_exec_stdin_event_t* event_;
};

/**
 * Bytes read from a child stream.
 * `StdoutEvent` and `StderrEvent` share this shape. `data` is empty when the
 * read failed, and otherwise it is the bytes the host says were read.
 */
class StdoutEvent {
public:
    explicit StdoutEvent(qcontrol_exec_stdout_event_t* event) noexcept : event_(event) {}

    std::int32_t pid() const { return event_ == nullptr ? -1 : detail::saturate_i32(static_cast<std::int64_t>(event_->pid)); }

    std::size_t count() const { return event_ == nullptr ? 0 : event_->count; }

    /** Byte count on success, or `-errno` on failure. */
    ssize_t result() const { return event_ == nullptr ? -1 : event_->result; }

    std::span<const std::byte> data() const { return read_bytes(event_); }

private:
    template <class Event>
    static std::span<const std::byte> read_bytes(const Event* event) {
        if (event == nullptr || event->buf == nullptr || event->result <= 0) {
            return {};
        }
        std::size_t count = static_cast<std::size_t>(event->result);
        if (count > event->count) {
            count = event->count;
        }
        return {static_cast<const std::byte*>(event->buf), count};
    }

    qcontrol_exec_stdout_event_t* event_;
};

/** Bytes read from the child's stderr. Same rules as `StdoutEvent`. */
class StderrEvent {
public:
    explicit StderrEvent(qcontrol_exec_stderr_event_t* event) noexcept : event_(event) {}

    std::int32_t pid() const { return event_ == nullptr ? -1 : detail::saturate_i32(static_cast<std::int64_t>(event_->pid)); }

    std::size_t count() const { return event_ == nullptr ? 0 : event_->count; }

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
    qcontrol_exec_stderr_event_t* event_;
};

/** Child exit. A zero signal means the process exited with `exit_code`. */
class ExitEvent {
public:
    explicit ExitEvent(qcontrol_exec_exit_event_t* event) noexcept : event_(event) {}

    std::int32_t pid() const { return event_ == nullptr ? -1 : detail::saturate_i32(static_cast<std::int64_t>(event_->pid)); }

    int exit_code() const { return event_ == nullptr ? 0 : event_->exit_code; }

    int exit_signal() const { return event_ == nullptr ? 0 : event_->exit_signal; }

    /** True when the host reported no signal. */
    bool exited_normally() const { return event_ != nullptr && event_->exit_signal == 0; }

private:
    qcontrol_exec_exit_event_t* event_;
};

/**
 * Borrowed identity passed into a stdin, stdout, or stderr transform.
 * `argv` follows the same counted C-string rule as `ExecEvent`.
 */
class ExecContext {
public:
    explicit ExecContext(qcontrol_exec_ctx_t* ctx) noexcept : ctx_(ctx) {}

    std::int32_t pid() const { return ctx_ == nullptr ? -1 : detail::saturate_i32(static_cast<std::int64_t>(ctx_->pid)); }

    std::string_view path() const {
        if (ctx_ == nullptr) {
            return {};
        }
        return borrowed_text(ctx_->path, ctx_->path_len);
    }

    std::optional<std::string_view> path_utf8() const {
        if (ctx_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(ctx_->path, ctx_->path_len);
    }

    std::size_t argc() const { return ctx_ == nullptr ? 0 : ctx_->argc; }

    ExecStringList argv() const {
        if (ctx_ == nullptr) {
            return {};
        }
        return ExecStringList(ctx_->argv, ctx_->argc);
    }

private:
    qcontrol_exec_ctx_t* ctx_;
};

/** Result of a stdin, stdout, or stderr callback. It cannot attach state. */
class ExecAction {
public:
    static ExecAction pass() { return ExecAction{QCONTROL_EXEC_ACTION_PASS, 0}; }

    /** Block with the host's default denial, EACCES. */
    static ExecAction block() { return ExecAction{QCONTROL_EXEC_ACTION_BLOCK, EACCES}; }

    static ExecAction block_errno(int err) { return ExecAction{QCONTROL_EXEC_ACTION_BLOCK_ERRNO, err}; }

    qcontrol_exec_action_t native() const {
        qcontrol_exec_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_EXEC_ACTION_BLOCK || type_ == QCONTROL_EXEC_ACTION_BLOCK_ERRNO) {
            out.errno_val = errno_;
        }
        return out;
    }

private:
    explicit ExecAction(qcontrol_exec_action_type_t type, int err) noexcept : type_(type), errno_(err) {}

    qcontrol_exec_action_type_t type_;
    int errno_;
};

namespace detail {

template <class T>
struct instance_slot;

template <class T>
instance_slot<T>& plugin_instance();

/**
 * One accepted exec session.
 * The host holds this address and passes it back on stdin, stdout, stderr,
 * exit, and transform. The user object and the C strings live here until exit.
 */
struct exec_owner;

/**
 * Calls `observer` with 1, 2, then 3 as an exec session is torn down.
 * 1 is the user object, 2 is the stored strings and patterns, 3 is the wrapper.
 */
inline thread_local void (*exec_release_observer)(int) noexcept = nullptr;

inline void release_exec_owner(void* state) noexcept;

/**
 * NUL-terminated list the host can walk until a null pointer.
 * The strings are copied because the caller's views die with the callback.
 * An interior NUL is rejected: the host reads each entry with `span`.
 */
struct exec_strings {
    std::vector<std::string> owned;
    std::vector<const char*> ptrs;
    bool set = false;

    const char* const* data() const { return set ? ptrs.data() : nullptr; }

    void clear() {
        owned.clear();
        ptrs.clear();
        set = false;
    }
};

inline void reject_exec_nul(std::string_view text) {
    if (text.find('\0') != std::string_view::npos) {
        throw std::invalid_argument("exec string contains an interior NUL");
    }
}

inline void assign_exec_strings(exec_strings& dest, std::span<const std::string_view> items) {
    exec_strings next;
    next.owned.reserve(items.size());
    for (std::string_view item : items) {
        reject_exec_nul(item);
        next.owned.emplace_back(item);
    }
    next.ptrs.reserve(next.owned.size() + 1);
    for (const std::string& item : next.owned) {
        next.ptrs.push_back(item.c_str());
    }
    next.ptrs.push_back(nullptr);
    next.set = true;
    dest = std::move(next);
}

struct exec_bytes {
    std::unique_ptr<char[]> data;
    std::size_t len = 0;
};

struct exec_transform {
    virtual ~exec_transform() = default;
    virtual qcontrol_exec_action_t call(void* user, qcontrol_exec_ctx_t* ctx, qcontrol_buffer_t* buf) = 0;
};

/**
 * One stdin, stdout, or stderr pipeline.
 * The host walks prefix, then replacements, then `config.transform`, then suffix.
 */
struct exec_rw {
    exec_bytes prefix;
    exec_bytes suffix;
    std::vector<exec_bytes> owned;
    std::vector<qcontrol_exec_pattern_t> patterns;
    std::unique_ptr<exec_transform> transform;
    qcontrol_exec_rw_config_t config{};
};

struct exec_owner {
    void* user = nullptr;
    void (*destroy_user)(void* user) noexcept = nullptr;
    std::string path;
    bool has_path = false;
    exec_strings set_argv;
    exec_strings prepend_argv;
    exec_strings append_argv;
    exec_strings set_env;
    exec_strings unset_env;
    std::string cwd;
    bool has_cwd = false;
    std::uint32_t set_uid = 0;
    std::uint32_t set_gid = 0;
    bool has_set_uid = false;
    bool has_set_gid = false;
    std::unique_ptr<exec_rw> stdin_rw;
    std::unique_ptr<exec_rw> stdout_rw;
    std::unique_ptr<exec_rw> stderr_rw;
    qcontrol_exec_action_type_t kind = QCONTROL_EXEC_ACTION_STATE;
};

inline exec_bytes copy_exec_bytes(std::string_view text) {
    exec_bytes out;
    if (text.empty()) {
        return out;
    }
    out.len = text.size();
    out.data = std::make_unique<char[]>(text.size());
    std::memcpy(out.data.get(), text.data(), text.size());
    return out;
}

inline void notify_exec_release(int step) noexcept {
    if (exec_release_observer != nullptr) {
        exec_release_observer(step);
    }
}

template <class T>
void destroy_exec_user(void* user) noexcept {
    delete static_cast<T*>(user);
}

inline void release_exec_owner(void* state) noexcept {
    if (state == nullptr) {
        return;
    }
    auto* owner = static_cast<exec_owner*>(state);

    // The user destructor can still read the path, argv, and pattern bytes.
    notify_exec_release(1);
    if (owner->user != nullptr) {
        void* user = owner->user;
        auto destroy_user = owner->destroy_user;
        owner->user = nullptr;
        owner->destroy_user = nullptr;
        if (destroy_user != nullptr) {
            destroy_user(user);
        }
    }

    notify_exec_release(2);
    owner->path.clear();
    owner->has_path = false;
    owner->cwd.clear();
    owner->has_cwd = false;
    owner->set_argv.clear();
    owner->prepend_argv.clear();
    owner->append_argv.clear();
    owner->set_env.clear();
    owner->unset_env.clear();
    owner->stdin_rw.reset();
    owner->stdout_rw.reset();
    owner->stderr_rw.reset();

    notify_exec_release(3);
    delete owner;
}

/**
 * True for the two exec-transform signatures.
 * The parameter comma stays inside a type alias so `is_same` can name the
 * signature. A two-argument member omits user state.
 */
template <class Method>
constexpr bool exec_transform_matches() {
    constexpr std::size_t arity = member_arity<Method>::value;
    if constexpr (arity == 2) {
        using Class = typename method_class<Method>::type;
        using Sig = ExecAction (Class::*)(const ExecContext&, ::qcontrol::Buffer&);
        using SigConst = ExecAction (Class::*)(const ExecContext&, ::qcontrol::Buffer&) const;
        return std::is_same_v<Method, Sig> || std::is_same_v<Method, SigConst>;
    } else if constexpr (arity == 3) {
        using Class = typename method_class<Method>::type;
        using State = std::remove_reference_t<typename method_state<Method>::type>;
        using Sig = ExecAction (Class::*)(State&, const ExecContext&, ::qcontrol::Buffer&);
        using SigConst = ExecAction (Class::*)(State&, const ExecContext&, ::qcontrol::Buffer&) const;
        return std::is_same_v<Method, Sig> || std::is_same_v<Method, SigConst>;
    } else {
        return false;
    }
}

template <class Method>
inline constexpr bool is_exec_transform = exec_transform_matches<Method>();

template <class Plugin, class Method>
struct exec_transform_impl : exec_transform {
    Method method;

    explicit exec_transform_impl(Method method) : method(method) {}

    /**
     * Call the author's transform member.
     * A stateful member with no stored user object is skipped. The state
     * argument is omitted when the member does not take one.
     */
    qcontrol_exec_action_t call(void* user, qcontrol_exec_ctx_t* ctx, qcontrol_buffer_t* buf) override {
        ExecContext view(ctx);
        Buffer buffer(buf);
        Plugin& self = plugin_instance<Plugin>().get();
        if constexpr (member_arity<Method>::value == 2) {
            return (self.*method)(view, buffer).native();
        } else {
            if (user == nullptr) {
                return ExecAction::pass().native();
            }
            using State = std::remove_reference_t<typename method_state<Method>::type>;
            return (self.*method)(*static_cast<State*>(user), view, buffer).native();
        }
    }
};

/**
 * Run the member transform for one stream.
 * `which` is 0 for stdin, 1 for stdout, and 2 for stderr. A throw is pass.
 */
inline qcontrol_exec_action_t run_exec_transform(void* state, qcontrol_exec_ctx_t* ctx, qcontrol_buffer_t* buf,
                                                 int which) {
    qcontrol_exec_action_t pass{};
    pass.type = QCONTROL_EXEC_ACTION_PASS;
    if (state == nullptr) {
        return pass;
    }
    auto* owner = static_cast<exec_owner*>(state);
    exec_rw* rw = which == 0 ? owner->stdin_rw.get() : which == 1 ? owner->stdout_rw.get() : owner->stderr_rw.get();
    if (rw == nullptr || rw->transform == nullptr) {
        return pass;
    }
    try {
        return rw->transform->call(owner->user, ctx, buf);
    } catch (...) {
        return pass;
    }
}

}  // namespace detail

/**
 * Declarative stdin, stdout, or stderr pipeline for one child.
 * The host applies prefix, then replacements, then the member transform,
 * then suffix. The bytes are owned here until a session copies them.
 */
class ExecRwConfig {
public:
    ExecRwConfig() = default;
    ExecRwConfig(ExecRwConfig&&) noexcept = default;
    ExecRwConfig& operator=(ExecRwConfig&&) noexcept = default;
    ExecRwConfig(const ExecRwConfig&) = delete;
    ExecRwConfig& operator=(const ExecRwConfig&) = delete;

    /**
     * Bytes prepended before replacements.
     * A named config stays in place. A temporary comes back as an rvalue so
     * the chain can move into a session.
     */
    ExecRwConfig& prefix(std::string_view bytes) & {
        prefix_ = std::string(bytes);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    ExecRwConfig&& prefix(std::string_view bytes) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).prefix(bytes));
    }

    /** Byte form of `prefix`. The span is copied into the config. */
    ExecRwConfig& prefix(std::span<const std::byte> bytes) & { return prefix(view_bytes(bytes)); }

    /** Same edit on a temporary, so the chain can move into a session. */
    ExecRwConfig&& prefix(std::span<const std::byte> bytes) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).prefix(bytes));
    }

    /** Bytes appended after the member transform. */
    ExecRwConfig& suffix(std::string_view bytes) & {
        suffix_ = std::string(bytes);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    ExecRwConfig&& suffix(std::string_view bytes) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).suffix(bytes));
    }

    /** Byte form of `suffix`. The span is copied into the config. */
    ExecRwConfig& suffix(std::span<const std::byte> bytes) & { return suffix(view_bytes(bytes)); }

    /** Same edit on a temporary, so the chain can move into a session. */
    ExecRwConfig&& suffix(std::span<const std::byte> bytes) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).suffix(bytes));
    }

    /** Append one replacement. The needle and replacement are copied. */
    ExecRwConfig& replace(std::string_view needle, std::string_view replacement) & {
        patterns_.emplace_back(needle, replacement);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    ExecRwConfig&& replace(std::string_view needle, std::string_view replacement) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).replace(needle, replacement));
    }

    /** Byte form of `replace`. Both spans are copied. */
    ExecRwConfig& replace(std::span<const std::byte> needle, std::span<const std::byte> replacement) & {
        patterns_.emplace_back(needle, replacement);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    ExecRwConfig&& replace(std::span<const std::byte> needle, std::span<const std::byte> replacement) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).replace(needle, replacement));
    }

    /** Append a list of replacements. */
    ExecRwConfig& patterns(std::span<const Pattern> patterns) & {
        patterns_.insert(patterns_.end(), patterns.begin(), patterns.end());
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    ExecRwConfig&& patterns(std::span<const Pattern> patterns) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).patterns(patterns));
    }

    /**
     * Member called between replacements and the suffix.
     * The member returns `ExecAction` and receives `ExecContext` and `Buffer`.
     * It takes the user state only when the session has one.
     */
    template <class Method>
    ExecRwConfig& transform(Method method) & {
        static_assert(detail::is_exec_transform<Method>,
                      "an exec transform is ExecAction(const ExecContext&, Buffer&) or "
                      "ExecAction(State&, const ExecContext&, Buffer&)");
        using Plugin = typename detail::method_class<Method>::type;
        transform_ = std::make_unique<detail::exec_transform_impl<Plugin, Method>>(method);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    template <class Method>
    ExecRwConfig&& transform(Method method) && {
        return detail::fluent_temporary(static_cast<ExecRwConfig&>(*this).transform(method));
    }

private:
    friend class ExecSession;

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
    std::unique_ptr<detail::exec_transform> transform_;
};

/**
 * Changes applied to one spawn, plus the user object for later callbacks.
 * `build` starts an empty session. A named session's methods return an
 * lvalue and leave that object in place. A temporary's methods return an
 * rvalue so the chain can move into `ExecResult::session`. Strings are
 * copied and kept until exit. The stream pipelines are `set_stdin`,
 * `set_stdout`, and `set_stderr` so the names stay callable after `<cstdio>`,
 * where `stdin`, `stdout`, and `stderr` may be macros.
 */
class ExecSession {
public:
    ExecSession(ExecSession&& other) noexcept : owner_(other.owner_) { other.owner_ = nullptr; }

    ExecSession& operator=(ExecSession&& other) noexcept {
        if (this != &other) {
            reset();
            owner_ = other.owner_;
            other.owner_ = nullptr;
        }
        return *this;
    }

    ExecSession(const ExecSession&) = delete;
    ExecSession& operator=(const ExecSession&) = delete;

    ~ExecSession() { reset(); }

    /**
     * Start a session that changes nothing and stores nothing.
     * The wrapper exists so argv and stream config can be attached later.
     */
    static ExecSession build() {
        ExecSession session;
        session.owner_ = new detail::exec_owner;
        session.owner_->kind = QCONTROL_EXEC_ACTION_SESSION;
        return session;
    }

    /**
     * Move `value` into the session as the user object.
     * A later call replaces the previous object. Later callbacks receive it.
     */
    template <class T>
    ExecSession& state(T value) & {
        T* created = new T(std::move(value));
        if (owner_->user != nullptr && owner_->destroy_user != nullptr) {
            owner_->destroy_user(owner_->user);
        }
        owner_->user = created;
        owner_->destroy_user = &detail::destroy_exec_user<T>;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    template <class T>
    ExecSession&& state(T value) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).state(std::move(value)));
    }

    /** Replace the executable path. An interior NUL is rejected. */
    ExecSession& set_path(std::string_view path) & {
        detail::reject_exec_nul(path);
        owner_->path.assign(path);
        owner_->has_path = true;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_path(std::string_view path) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_path(path));
    }

    /** Replace the argument vector. An empty span is an empty argument list. */
    ExecSession& set_argv(std::span<const std::string_view> argv) & {
        detail::assign_exec_strings(owner_->set_argv, argv);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_argv(std::span<const std::string_view> argv) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_argv(argv));
    }

    /** Arguments inserted before the ones that remain. */
    ExecSession& prepend_argv(std::span<const std::string_view> argv) & {
        detail::assign_exec_strings(owner_->prepend_argv, argv);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& prepend_argv(std::span<const std::string_view> argv) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).prepend_argv(argv));
    }

    /** Arguments inserted after the ones that remain. */
    ExecSession& append_argv(std::span<const std::string_view> argv) & {
        detail::assign_exec_strings(owner_->append_argv, argv);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& append_argv(std::span<const std::string_view> argv) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).append_argv(argv));
    }

    /**
     * Environment entries to add or replace, as key and value.
     * The host receives them as `KEY=VALUE` C strings.
     */
    ExecSession& set_env(std::span<const std::pair<std::string_view, std::string_view>> env) & {
        std::vector<std::string_view> joined;
        std::vector<std::string> storage;
        storage.reserve(env.size());
        joined.reserve(env.size());
        for (const auto& item : env) {
            detail::reject_exec_nul(item.first);
            detail::reject_exec_nul(item.second);
            storage.push_back(std::string(item.first) + "=" + std::string(item.second));
            joined.push_back(storage.back());
        }
        detail::assign_exec_strings(owner_->set_env, joined);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_env(std::span<const std::pair<std::string_view, std::string_view>> env) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_env(env));
    }

    /** Environment keys to remove. */
    ExecSession& unset_env(std::span<const std::string_view> keys) & {
        detail::assign_exec_strings(owner_->unset_env, keys);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& unset_env(std::span<const std::string_view> keys) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).unset_env(keys));
    }

    /** Replace the working directory. An interior NUL is rejected. */
    ExecSession& set_cwd(std::string_view cwd) & {
        detail::reject_exec_nul(cwd);
        owner_->cwd.assign(cwd);
        owner_->has_cwd = true;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_cwd(std::string_view cwd) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_cwd(cwd));
    }

    /** Ask the host to launch the child as this user. */
    ExecSession& set_uid(std::uint32_t uid) & {
        owner_->set_uid = uid;
        owner_->has_set_uid = true;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_uid(std::uint32_t uid) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_uid(uid));
    }

    /** Ask the host to launch the child as this group. */
    ExecSession& set_gid(std::uint32_t gid) & {
        owner_->set_gid = gid;
        owner_->has_set_gid = true;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_gid(std::uint32_t gid) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_gid(gid));
    }

    /**
     * Move `config` into the stdin pipeline.
     * The name is `set_stdin` so a call site that included `<cstdio>` still
     * compiles. `stdin` may be a macro in that header.
     */
    ExecSession& set_stdin(ExecRwConfig&& config) & {
        adopt(owner_->stdin_rw, std::move(config), 0);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_stdin(ExecRwConfig&& config) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_stdin(std::move(config)));
    }

    /** Move `config` into the stdout pipeline. */
    ExecSession& set_stdout(ExecRwConfig&& config) & {
        adopt(owner_->stdout_rw, std::move(config), 1);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_stdout(ExecRwConfig&& config) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_stdout(std::move(config)));
    }

    /** Move `config` into the stderr pipeline. */
    ExecSession& set_stderr(ExecRwConfig&& config) & {
        adopt(owner_->stderr_rw, std::move(config), 2);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an exec result. */
    ExecSession&& set_stderr(ExecRwConfig&& config) && {
        return detail::fluent_temporary(static_cast<ExecSession&>(*this).set_stderr(std::move(config)));
    }

private:
    friend class ExecResult;

    ExecSession() = default;

    void reset() noexcept {
        if (owner_ != nullptr) {
            detail::release_exec_owner(owner_);
            owner_ = nullptr;
        }
    }

    /**
     * Hand the wrapper to an exec result.
     * The session destructor must not free it after this.
     */
    detail::exec_owner* release() noexcept {
        detail::exec_owner* owner = owner_;
        owner_ = nullptr;
        return owner;
    }

    /**
     * Copy one pipeline into the session.
     * `which` selects the C transform entry the host will call. An empty
     * config clears that stream.
     */
    static void adopt(std::unique_ptr<detail::exec_rw>& dest, ExecRwConfig config, int which) {
        if (!config.engaged()) {
            dest.reset();
            return;
        }
        auto rw = std::make_unique<detail::exec_rw>();
        rw->prefix = detail::copy_exec_bytes(config.prefix_);
        rw->suffix = detail::copy_exec_bytes(config.suffix_);
        rw->patterns.reserve(config.patterns_.size());
        rw->owned.reserve(config.patterns_.size() * 2);
        for (const Pattern& pattern : config.patterns_) {
            detail::exec_bytes needle = detail::copy_exec_bytes(pattern.needle());
            detail::exec_bytes replacement = detail::copy_exec_bytes(pattern.replacement());
            qcontrol_exec_pattern_t c_pattern{};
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
        rw->config.transform = rw->transform == nullptr            ? nullptr
                               : which == 0                        ? qcontrol_cpp_exec_stdin_transform
                               : which == 1                        ? qcontrol_cpp_exec_stdout_transform
                                                                   : qcontrol_cpp_exec_stderr_transform;
        dest = std::move(rw);
    }

    detail::exec_owner* owner_ = nullptr;
};

/**
 * Result of `on_exec`.
 * Pass and block decide the spawn and store nothing. `track` stores a user
 * object with no rewrites. `session` stores a full `ExecSession`.
 */
class ExecResult {
public:
    static ExecResult pass() { return ExecResult{QCONTROL_EXEC_ACTION_PASS, 0, nullptr}; }

    /** Block with the host's default denial, EACCES. */
    static ExecResult block() { return ExecResult{QCONTROL_EXEC_ACTION_BLOCK, EACCES, nullptr}; }

    static ExecResult block_errno(int err) { return ExecResult{QCONTROL_EXEC_ACTION_BLOCK_ERRNO, err, nullptr}; }

    /**
     * Store `value` and select the C state action.
     * Later stdin, stdout, stderr, and exit callbacks receive that object.
     */
    template <class T>
    static ExecResult track(T value) {
        auto* owner = new detail::exec_owner;
        try {
            owner->user = new T(std::move(value));
        } catch (...) {
            delete owner;
            throw;
        }
        owner->destroy_user = &detail::destroy_exec_user<T>;
        owner->kind = QCONTROL_EXEC_ACTION_STATE;
        return ExecResult{QCONTROL_EXEC_ACTION_STATE, 0, owner};
    }

    /**
     * Select the C session action and take ownership of `session`.
     * The argument is an rvalue because a session owns its wrapper.
     */
    static ExecResult session(ExecSession&& session) {
        return ExecResult{QCONTROL_EXEC_ACTION_SESSION, 0, session.release()};
    }

    ExecResult(ExecResult&& other) noexcept
        : type_(other.type_), errno_(other.errno_), owner_(other.owner_), published_(other.published_) {
        other.owner_ = nullptr;
        other.published_ = true;
    }

    ExecResult& operator=(ExecResult&& other) noexcept {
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

    ExecResult(const ExecResult&) = delete;
    ExecResult& operator=(const ExecResult&) = delete;

    ~ExecResult() { drop(); }

    /**
     * C result the host reads after `on_exec` returns.
     * The first call publishes the session: this object no longer frees it,
     * because the host now owns the pointer until exit.
     */
    qcontrol_exec_action_t native() const {
        published_ = true;
        qcontrol_exec_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_EXEC_ACTION_BLOCK || type_ == QCONTROL_EXEC_ACTION_BLOCK_ERRNO) {
            out.errno_val = errno_;
        } else if (type_ == QCONTROL_EXEC_ACTION_STATE) {
            out.state = owner_;
        } else if (type_ == QCONTROL_EXEC_ACTION_SESSION && owner_ != nullptr) {
            out.session.state = owner_;
            out.session.set_path = owner_->has_path ? owner_->path.c_str() : nullptr;
            out.session.set_argv = owner_->set_argv.data();
            out.session.prepend_argv = owner_->prepend_argv.data();
            out.session.append_argv = owner_->append_argv.data();
            out.session.set_env = owner_->set_env.data();
            out.session.unset_env = owner_->unset_env.data();
            out.session.set_cwd = owner_->has_cwd ? owner_->cwd.c_str() : nullptr;
            out.session.set_uid = static_cast<uid_t>(owner_->set_uid);
            out.session.set_gid = static_cast<gid_t>(owner_->set_gid);
            out.session.has_set_uid = owner_->has_set_uid ? 1 : 0;
            out.session.has_set_gid = owner_->has_set_gid ? 1 : 0;
            out.session.stdin_config = owner_->stdin_rw == nullptr ? nullptr : &owner_->stdin_rw->config;
            out.session.stdout_config = owner_->stdout_rw == nullptr ? nullptr : &owner_->stdout_rw->config;
            out.session.stderr_config = owner_->stderr_rw == nullptr ? nullptr : &owner_->stderr_rw->config;
        }
        return out;
    }

private:
    ExecResult(qcontrol_exec_action_type_t type, int err, detail::exec_owner* owner) noexcept
        : type_(type), errno_(err), owner_(owner) {}

    void drop() noexcept {
        if (!published_ && owner_ != nullptr) {
            detail::release_exec_owner(owner_);
        }
        owner_ = nullptr;
        published_ = true;
    }

    qcontrol_exec_action_type_t type_ = QCONTROL_EXEC_ACTION_PASS;
    int errno_ = 0;
    detail::exec_owner* owner_ = nullptr;
    mutable bool published_ = false;
};

}  // namespace qcontrol

/** Host entry for a stdin transform. The session wrapper is the state pointer. */
extern "C" inline qcontrol_exec_action_t qcontrol_cpp_exec_stdin_transform(void* state, qcontrol_exec_ctx_t* ctx,
                                                                          qcontrol_buffer_t* buf) {
    return qcontrol::detail::run_exec_transform(state, ctx, buf, 0);
}

/** Host entry for a stdout transform. Same wrapper rule as stdin. */
extern "C" inline qcontrol_exec_action_t qcontrol_cpp_exec_stdout_transform(void* state, qcontrol_exec_ctx_t* ctx,
                                                                           qcontrol_buffer_t* buf) {
    return qcontrol::detail::run_exec_transform(state, ctx, buf, 1);
}

/** Host entry for a stderr transform. Same wrapper rule as stdin. */
extern "C" inline qcontrol_exec_action_t qcontrol_cpp_exec_stderr_transform(void* state, qcontrol_exec_ctx_t* ctx,
                                                                           qcontrol_buffer_t* buf) {
    return qcontrol::detail::run_exec_transform(state, ctx, buf, 2);
}

/**
 * Exit entry used when the author did not register `on_exec_exit`.
 * The host only frees session memory by calling the exit slot, so an exec
 * that can return state still needs a function there.
 */
extern "C" inline void qcontrol_cpp_exec_exit_release(void* state, qcontrol_exec_exit_event_t*) {
    qcontrol::detail::release_exec_owner(state);
}

#endif

/**
 * @file qcontrol/file.hpp
 * @brief File events, actions, and per-file sessions for the C++ plugin SDK.
 *
 * Events borrow the host record for one callback. Actions are values the
 * callback returns; the trampoline copies them into the C result. A session
 * stores the user object and the owned transform bytes until file close.
 */
#ifndef QCONTROL_FILE_HPP
#define QCONTROL_FILE_HPP

#include <qcontrol/file.h>

#include "buffer.hpp"
#include "bytes.hpp"

extern "C" qcontrol_file_action_t qcontrol_cpp_file_read_transform(void* state, qcontrol_file_ctx_t* ctx,
                                                                  qcontrol_buffer_t* buf);
extern "C" qcontrol_file_action_t qcontrol_cpp_file_write_transform(void* state, qcontrol_file_ctx_t* ctx,
                                                                   qcontrol_buffer_t* buf);
extern "C" void qcontrol_cpp_file_close_release(void* state, qcontrol_file_close_event_t* event);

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

class FileContext;
class FileRwConfig;
class FileSession;
class Pattern;

namespace detail {

template <class T>
struct instance_slot;

/**
 * The one plugin object for an author type.
 * Session transforms call back into that object. The definition lives with
 * registration; this declaration lets the file session name it.
 */
template <class T>
instance_slot<T>& plugin_instance();

/**
 * One accepted file session.
 * The host holds this address and passes it back on read, write, close, and
 * transform. The user object, redirected path, and pattern bytes live here
 * until close.
 */
struct file_owner;

/**
 * Calls `observer` with 1, 2, then 3 as a session is torn down.
 * 1 is the user object, 2 is the path and pattern storage, 3 is the wrapper.
 * A null observer skips the notification. The pointer is one for the whole
 * plugin, so every translation unit sees the same slot.
 */
inline thread_local void (*file_release_observer)(int) noexcept = nullptr;

/**
 * Free a session the host is done with.
 * Null is a no-op, which is what an untracked close delivers. The user object
 * dies first, while the path and pattern bytes are still allocated. Those
 * bytes die next. The wrapper that held the pointers dies last.
 */
inline void release_file_owner(void* state) noexcept;

}  // namespace detail

/**
 * Borrowed view of one host file-open record.
 * The reference is valid only for the callback that received it.
 */
class FileOpenEvent {
public:
    explicit FileOpenEvent(qcontrol_file_open_event_t* event) noexcept : event_(event) {}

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

    int flags() const { return event_ == nullptr ? 0 : event_->flags; }

    unsigned mode() const { return event_ == nullptr ? 0u : event_->mode; }

    /** File descriptor on success, or `-errno` when the open failed. */
    int result() const { return event_ == nullptr ? -1 : event_->result; }

    /** True when `result` is a file descriptor. */
    bool succeeded() const { return event_ != nullptr && event_->result >= 0; }

    /**
     * The file descriptor, or empty when the open failed.
     * A result below zero is `-errno`, not a descriptor the plugin can use.
     */
    std::optional<int> fd() const {
        if (!succeeded()) {
            return std::nullopt;
        }
        return event_->result;
    }

private:
    qcontrol_file_open_event_t* event_;
};

/** Borrowed view of one host file-read record. */
class FileReadEvent {
public:
    explicit FileReadEvent(qcontrol_file_read_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    /** Bytes the process asked to read. */
    std::size_t count() const { return event_ == nullptr ? 0u : event_->count; }

    /** Bytes actually read, or `-errno` on failure. */
    std::int64_t result() const {
        return event_ == nullptr ? static_cast<std::int64_t>(-1) : static_cast<std::int64_t>(event_->result);
    }

    /**
     * Bytes actually read.
     * A failed read is empty. The length is `result`, not the requested count.
     */
    std::span<const std::byte> data() const {
        if (event_ == nullptr || event_->result < 0 || event_->buf == nullptr) {
            return {};
        }
        return {static_cast<const std::byte*>(event_->buf), static_cast<std::size_t>(event_->result)};
    }

private:
    qcontrol_file_read_event_t* event_;
};

/** Borrowed view of one host file-write record. */
class FileWriteEvent {
public:
    explicit FileWriteEvent(qcontrol_file_write_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    /** Bytes the process asked to write. */
    std::size_t count() const { return event_ == nullptr ? 0u : event_->count; }

    /** Bytes written, or `-errno` on failure. */
    std::int64_t result() const {
        return event_ == nullptr ? static_cast<std::int64_t>(-1) : static_cast<std::int64_t>(event_->result);
    }

    /**
     * Bytes the process asked to write.
     * The length is the request size. It does not shrink when the write fails.
     */
    std::span<const std::byte> data() const {
        if (event_ == nullptr || event_->buf == nullptr || event_->count == 0) {
            return {};
        }
        return {static_cast<const std::byte*>(event_->buf), event_->count};
    }

private:
    qcontrol_file_write_event_t* event_;
};

/** Borrowed view of one host file-close record. */
class FileCloseEvent {
public:
    explicit FileCloseEvent(qcontrol_file_close_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    /** Zero on success, or `-errno` on failure. */
    int result() const { return event_ == nullptr ? -1 : event_->result; }

    /** True only when the host reported a zero result. */
    bool succeeded() const { return event_ != nullptr && event_->result == 0; }

private:
    qcontrol_file_close_event_t* event_;
};

/**
 * Path operation that has no file-descriptor session.
 * The values match the C operation and policy enumerations.
 */
enum class FileOpKind {
    access = QCONTROL_FILE_OP_ACCESS,
    stat = QCONTROL_FILE_OP_STAT,
    readlink = QCONTROL_FILE_OP_READLINK,
    opendir = QCONTROL_FILE_OP_OPENDIR,
    rename = QCONTROL_FILE_OP_RENAME,
    unlink = QCONTROL_FILE_OP_UNLINK,
    mkdir = QCONTROL_FILE_OP_MKDIR,
    rmdir = QCONTROL_FILE_OP_RMDIR,
    link = QCONTROL_FILE_OP_LINK,
    symlink = QCONTROL_FILE_OP_SYMLINK,
    chmod = QCONTROL_FILE_OP_CHMOD,
    chown = QCONTROL_FILE_OP_CHOWN,
};

/** Coarse read versus write bucket for a path operation. */
enum class FilePolicyClass {
    read = QCONTROL_FILE_POLICY_CLASS_READ,
    write = QCONTROL_FILE_POLICY_CLASS_WRITE,
};

/** Borrowed view of one host path-operation record. */
class FileOpEvent {
public:
    explicit FileOpEvent(qcontrol_file_op_event_t* event) noexcept : event_(event) {}

    FileOpKind kind() const {
        if (event_ == nullptr) {
            return FileOpKind::access;
        }
        return static_cast<FileOpKind>(event_->kind);
    }

    FilePolicyClass policy_class() const {
        if (event_ == nullptr) {
            return FilePolicyClass::read;
        }
        return static_cast<FilePolicyClass>(event_->policy_class);
    }

    /** Primary path at the host length. A missing path is empty. */
    std::string_view path() const {
        if (event_ == nullptr) {
            return {};
        }
        return borrowed_text(event_->path, event_->path_len);
    }

    /** `path()` when those bytes are UTF-8. Invalid UTF-8 is empty. */
    std::optional<std::string_view> path_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->path, event_->path_len);
    }

    /**
     * Second path for rename, link, and symlink.
     * A one-path operation is empty.
     */
    std::string_view secondary_path() const {
        if (event_ == nullptr) {
            return {};
        }
        return borrowed_text(event_->secondary_path, event_->secondary_path_len);
    }

    /** `secondary_path()` when those bytes are UTF-8. Invalid UTF-8 is empty. */
    std::optional<std::string_view> secondary_path_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->secondary_path, event_->secondary_path_len);
    }

    /** Directory descriptor for the primary path, or -1 when it does not apply. */
    int dirfd() const { return event_ == nullptr ? -1 : event_->dirfd; }

    /** Directory descriptor for the secondary path, or -1 when it does not apply. */
    int secondary_dirfd() const { return event_ == nullptr ? -1 : event_->secondary_dirfd; }

    int at_flags() const { return event_ == nullptr ? 0 : event_->at_flags; }

    /** Zero on success, or `-errno` on failure. */
    int result() const { return event_ == nullptr ? -1 : event_->result; }

    /** True only when the host reported a zero result. */
    bool succeeded() const { return event_ != nullptr && event_->result == 0; }

private:
    qcontrol_file_op_event_t* event_;
};

/**
 * Borrowed file identity passed into a read or write transform.
 * The path may be empty when the descriptor was not tracked from open.
 */
class FileContext {
public:
    explicit FileContext(qcontrol_file_ctx_t* ctx) noexcept : ctx_(ctx) {}

    int fd() const { return ctx_ == nullptr ? -1 : ctx_->fd; }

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

    int flags() const { return ctx_ == nullptr ? 0 : ctx_->flags; }

private:
    qcontrol_file_ctx_t* ctx_;
};

/**
 * Result of a file read or write callback. It can pass or block.
 * It cannot attach session state; that choice belongs to open.
 */
class FileAction {
public:
    static FileAction pass() { return FileAction{QCONTROL_FILE_ACTION_PASS, 0}; }

    /** Block with the host's default denial, EACCES. */
    static FileAction block() { return FileAction{QCONTROL_FILE_ACTION_BLOCK, EACCES}; }

    static FileAction block_errno(int err) { return FileAction{QCONTROL_FILE_ACTION_BLOCK_ERRNO, err}; }

    qcontrol_file_action_t native() const {
        qcontrol_file_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_FILE_ACTION_BLOCK || type_ == QCONTROL_FILE_ACTION_BLOCK_ERRNO) {
            out.errno_val = errno_;
        }
        return out;
    }

private:
    explicit FileAction(qcontrol_file_action_type_t type, int err) noexcept : type_(type), errno_(err) {}

    qcontrol_file_action_type_t type_;
    int errno_;
};

/** Result of a path operation that has no file-descriptor session. */
class FileOpAction {
public:
    static FileOpAction pass() { return FileOpAction{QCONTROL_FILE_OP_ACTION_PASS, 0}; }

    /** Block with the host's default denial, EACCES. */
    static FileOpAction block() { return FileOpAction{QCONTROL_FILE_OP_ACTION_BLOCK, EACCES}; }

    static FileOpAction block_errno(int err) {
        return FileOpAction{QCONTROL_FILE_OP_ACTION_BLOCK_ERRNO, err};
    }

    qcontrol_file_op_action_t native() const {
        qcontrol_file_op_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_FILE_OP_ACTION_BLOCK || type_ == QCONTROL_FILE_OP_ACTION_BLOCK_ERRNO) {
            out.errno_val = errno_;
        }
        return out;
    }

private:
    explicit FileOpAction(qcontrol_file_op_action_type_t type, int err) noexcept
        : type_(type), errno_(err) {}

    qcontrol_file_op_action_type_t type_;
    int errno_;
};

namespace detail {

/**
 * Owned copy of one needle or replacement.
 * The C pattern points into this storage, so the bytes have to outlive the
 * builder that supplied them.
 */
struct file_bytes {
    std::unique_ptr<char[]> data;
    std::size_t len = 0;
};

/**
 * Invoke a member transform stored on one read or write config.
 * The holder keeps the member pointer with the session, so two files can
 * use two different members.
 */
struct file_transform {
    virtual ~file_transform() = default;
    virtual qcontrol_file_action_t call(void* user, qcontrol_file_ctx_t* ctx, qcontrol_buffer_t* buf) = 0;
};

/**
 * Read or write pipeline owned by one session.
 * The host walks prefix, then replacements, then `config.transform`, then
 * suffix. `config` points at the bytes in this object.
 */
struct file_rw {
    file_bytes prefix;
    file_bytes suffix;
    std::vector<file_bytes> owned;
    std::vector<qcontrol_file_pattern_t> patterns;
    std::unique_ptr<file_transform> transform;
    qcontrol_file_rw_config_t config{};
};

struct file_owner {
    void* user = nullptr;
    void (*destroy_user)(void* user) noexcept = nullptr;
    file_bytes path;
    bool has_path = false;
    int set_flags = QCONTROL_FILE_FLAGS_UNCHANGED;
    unsigned set_mode = 0;
    std::unique_ptr<file_rw> read;
    std::unique_ptr<file_rw> write;
    qcontrol_file_action_type_t kind = QCONTROL_FILE_ACTION_STATE;
};

/**
 * Copy `text` into storage the session owns.
 * An empty view stays a null pointer so the host treats it as absent.
 */
inline file_bytes copy_file_bytes(std::string_view text) {
    file_bytes out;
    if (text.empty()) {
        return out;
    }
    out.len = text.size();
    out.data = std::make_unique<char[]>(text.size());
    std::memcpy(out.data.get(), text.data(), text.size());
    return out;
}

/**
 * Run the member transform for one direction.
 * A missing member is pass. A throw from the member is pass, so a transform
 * cannot leak an exception into the host.
 */
inline qcontrol_file_action_t run_file_transform(void* state, qcontrol_file_ctx_t* ctx, qcontrol_buffer_t* buf,
                                                 bool reading) {
    qcontrol_file_action_t pass{};
    pass.type = QCONTROL_FILE_ACTION_PASS;
    if (state == nullptr) {
        return pass;
    }
    auto* owner = static_cast<file_owner*>(state);
    file_rw* rw = reading ? owner->read.get() : owner->write.get();
    if (rw == nullptr || rw->transform == nullptr) {
        return pass;
    }
    try {
        return rw->transform->call(owner->user, ctx, buf);
    } catch (...) {
        return pass;
    }
}

template <class T>
void destroy_user_object(void* user) noexcept {
    delete static_cast<T*>(user);
}

inline void notify_file_release(int step) noexcept {
    if (file_release_observer != nullptr) {
        file_release_observer(step);
    }
}

inline void release_file_owner(void* state) noexcept {
    if (state == nullptr) {
        return;
    }
    auto* owner = static_cast<file_owner*>(state);

    // The user destructor can still read the path and pattern bytes.
    notify_file_release(1);
    if (owner->user != nullptr) {
        void* user = owner->user;
        auto destroy_user = owner->destroy_user;
        owner->user = nullptr;
        owner->destroy_user = nullptr;
        if (destroy_user != nullptr) {
            destroy_user(user);
        }
    }

    // Prefix, suffix, needle, replacement, and the redirected path.
    notify_file_release(2);
    owner->path = file_bytes{};
    owner->has_path = false;
    owner->read.reset();
    owner->write.reset();

    notify_file_release(3);
    delete owner;
}

/**
 * First argument of a member pointer, when it has one.
 * Transform members put the user state there only in the three-argument form.
 */
template <class Method>
struct method_state {
    using type = void;
};

template <class R, class C, class A0, class... Rest>
struct method_state<R (C::*)(A0, Rest...)> {
    using type = A0;
};

template <class R, class C, class A0, class... Rest>
struct method_state<R (C::*)(A0, Rest...) const> : method_state<R (C::*)(A0, Rest...)> {};

template <class Method>
struct method_class;

template <class R, class C, class... Args>
struct method_class<R (C::*)(Args...)> {
    using type = C;
};

template <class R, class C, class... Args>
struct method_class<R (C::*)(Args...) const> {
    using type = C;
};

/** How many parameters a member pointer takes. Other types count as zero. */
template <class Method>
struct member_arity : std::integral_constant<std::size_t, 0> {};

template <class R, class C, class... Args>
struct member_arity<R (C::*)(Args...)> : std::integral_constant<std::size_t, sizeof...(Args)> {};

template <class R, class C, class... Args>
struct member_arity<R (C::*)(Args...) const> : member_arity<R (C::*)(Args...)> {};

/**
 * True for the two file-transform signatures.
 * A two-argument member omits user state. A three-argument member takes it
 * first. Anything else is false, including types that are not member pointers.
 * The signatures are named in a function so the parameter comma stays inside
 * a type alias. Spelling that comma directly in `is_same` makes the template
 * argument ill-formed.
 */
template <class Method>
constexpr bool file_transform_matches() {
    constexpr std::size_t arity = member_arity<Method>::value;
    if constexpr (arity == 2) {
        using Class = typename method_class<Method>::type;
        using Sig = FileAction (Class::*)(const FileContext&, ::qcontrol::Buffer&);
        using SigConst = FileAction (Class::*)(const FileContext&, ::qcontrol::Buffer&) const;
        return std::is_same_v<Method, Sig> || std::is_same_v<Method, SigConst>;
    } else if constexpr (arity == 3) {
        using Class = typename method_class<Method>::type;
        using State = std::remove_reference_t<typename method_state<Method>::type>;
        using Sig = FileAction (Class::*)(State&, const FileContext&, ::qcontrol::Buffer&);
        using SigConst = FileAction (Class::*)(State&, const FileContext&, ::qcontrol::Buffer&) const;
        return std::is_same_v<Method, Sig> || std::is_same_v<Method, SigConst>;
    } else {
        return false;
    }
}

template <class Method>
inline constexpr bool is_file_transform = file_transform_matches<Method>();

template <class Plugin, class Method>
struct file_transform_impl : file_transform {
    Method method;

    explicit file_transform_impl(Method method) : method(method) {}

    /**
     * Call the author's transform member.
     * A stateful member with no stored user object is skipped. The state
     * argument is omitted when the member does not take one.
     */
    qcontrol_file_action_t call(void* user, qcontrol_file_ctx_t* ctx, qcontrol_buffer_t* buf) override {
        FileContext view(ctx);
        Buffer buffer(buf);
        Plugin& self = plugin_instance<Plugin>().get();
        if constexpr (member_arity<Method>::value == 2) {
            return (self.*method)(view, buffer).native();
        } else {
            if (user == nullptr) {
                return FileAction::pass().native();
            }
            using State = std::remove_reference_t<typename method_state<Method>::type>;
            return (self.*method)(*static_cast<State*>(user), view, buffer).native();
        }
    }
};

}  // namespace detail

/**
 * One owned needle and its replacement.
 * The bytes are copied at construction. The session keeps its own copy after
 * the pattern is moved into a read or write config.
 */
class Pattern {
public:
    Pattern(std::string_view needle, std::string_view replacement)
        : needle_(needle), replacement_(replacement) {}

    Pattern(std::span<const std::byte> needle, std::span<const std::byte> replacement)
        : needle_(from_bytes(needle)), replacement_(from_bytes(replacement)) {}

    std::string_view needle() const { return needle_; }
    std::string_view replacement() const { return replacement_; }

private:
    /** Copy span bytes. An empty span stays an empty string and does not read a null pointer. */
    static std::string from_bytes(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return {};
        }
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    std::string needle_;
    std::string replacement_;
};

/**
 * Declarative read or write pipeline for one file.
 * The host applies prefix, then replacements, then the member transform,
 * then suffix. The bytes are owned here until a session copies them.
 */
class FileRwConfig {
public:
    FileRwConfig() = default;
    FileRwConfig(FileRwConfig&&) noexcept = default;
    FileRwConfig& operator=(FileRwConfig&&) noexcept = default;
    FileRwConfig(const FileRwConfig&) = delete;
    FileRwConfig& operator=(const FileRwConfig&) = delete;

    /**
     * Bytes prepended before replacements. An empty view clears the prefix.
     * A named config is returned as an lvalue and stays in place. A temporary
     * is returned as an rvalue so the chain can move into a session.
     */
    FileRwConfig& prefix(std::string_view bytes) & {
        prefix_ = std::string(bytes);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    FileRwConfig&& prefix(std::string_view bytes) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).prefix(bytes));
    }

    /** Byte form of `prefix`. The span is copied into the config. */
    FileRwConfig& prefix(std::span<const std::byte> bytes) & { return prefix(view_bytes(bytes)); }

    /** Same edit on a temporary, so the chain can move into a session. */
    FileRwConfig&& prefix(std::span<const std::byte> bytes) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).prefix(bytes));
    }

    /** Bytes appended after the member transform. An empty view clears the suffix. */
    FileRwConfig& suffix(std::string_view bytes) & {
        suffix_ = std::string(bytes);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    FileRwConfig&& suffix(std::string_view bytes) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).suffix(bytes));
    }

    /** Byte form of `suffix`. The span is copied into the config. */
    FileRwConfig& suffix(std::span<const std::byte> bytes) & { return suffix(view_bytes(bytes)); }

    /** Same edit on a temporary, so the chain can move into a session. */
    FileRwConfig&& suffix(std::span<const std::byte> bytes) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).suffix(bytes));
    }

    /** Append one replacement. The needle and replacement are copied. */
    FileRwConfig& replace(std::string_view needle, std::string_view replacement) & {
        patterns_.emplace_back(needle, replacement);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    FileRwConfig&& replace(std::string_view needle, std::string_view replacement) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).replace(needle, replacement));
    }

    /** Byte form of `replace`. Both spans are copied. */
    FileRwConfig& replace(std::span<const std::byte> needle, std::span<const std::byte> replacement) & {
        patterns_.emplace_back(needle, replacement);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    FileRwConfig&& replace(std::span<const std::byte> needle, std::span<const std::byte> replacement) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).replace(needle, replacement));
    }

    /** Append a list of replacements. */
    FileRwConfig& patterns(std::span<const Pattern> patterns) & {
        patterns_.insert(patterns_.end(), patterns.begin(), patterns.end());
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    FileRwConfig&& patterns(std::span<const Pattern> patterns) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).patterns(patterns));
    }

    /**
     * Member called between replacements and the suffix.
     * The member takes the user state only when the session has one. The
     * pointer is stored with the config, not in a process-wide slot.
     */
    template <class Method>
    FileRwConfig& transform(Method method) & {
        static_assert(detail::is_file_transform<Method>,
                      "a file transform is FileAction(const FileContext&, Buffer&) or "
                      "FileAction(State&, const FileContext&, Buffer&)");
        using Plugin = typename detail::method_class<Method>::type;
        transform_ = std::make_unique<detail::file_transform_impl<Plugin, Method>>(method);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    template <class Method>
    FileRwConfig&& transform(Method method) && {
        return detail::fluent_temporary(static_cast<FileRwConfig&>(*this).transform(method));
    }

private:
    friend class FileSession;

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
    std::unique_ptr<detail::file_transform> transform_;
};

/**
 * Per-file configuration returned from `on_file_open`.
 * `build()` starts an empty session. Methods on a named session return an
 * lvalue and leave that object in place. Methods on a temporary return an
 * rvalue so the chain can move into an open result. Unset flags stay
 * "unchanged". Unset mode stays 0.
 */
class FileSession {
public:
    FileSession(FileSession&& other) noexcept : owner_(other.owner_) { other.owner_ = nullptr; }

    FileSession& operator=(FileSession&& other) noexcept {
        if (this != &other) {
            reset();
            owner_ = other.owner_;
            other.owner_ = nullptr;
        }
        return *this;
    }

    FileSession(const FileSession&) = delete;
    FileSession& operator=(const FileSession&) = delete;

    ~FileSession() { reset(); }

    /**
     * Start a session that changes nothing and stores nothing.
     * The wrapper exists so read and write config can be attached later.
     */
    static FileSession build() {
        FileSession session;
        session.owner_ = new detail::file_owner;
        session.owner_->kind = QCONTROL_FILE_ACTION_SESSION;
        return session;
    }

    /**
     * Move `value` into the session as the user object.
     * A later call replaces the previous object. Read and write callbacks
     * receive this object. The session itself is not copied.
     */
    template <class T>
    FileSession& state(T value) & {
        T* created = new T(std::move(value));
        if (owner_->user != nullptr && owner_->destroy_user != nullptr) {
            owner_->destroy_user(owner_->user);
        }
        owner_->user = created;
        owner_->destroy_user = &detail::destroy_user_object<T>;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an open result. */
    template <class T>
    FileSession&& state(T value) && {
        return detail::fluent_temporary(static_cast<FileSession&>(*this).state(std::move(value)));
    }

    /**
     * Move `config` into the session's read pipeline.
     * The argument is an rvalue because the config owns its pattern bytes and
     * cannot be copied. A fluent temporary binds here.
     */
    FileSession& read(FileRwConfig&& config) & {
        adopt(owner_->read, std::move(config), true);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an open result. */
    FileSession&& read(FileRwConfig&& config) && {
        return detail::fluent_temporary(static_cast<FileSession&>(*this).read(std::move(config)));
    }

    /** Move `config` into the session's write pipeline. */
    FileSession& write(FileRwConfig&& config) & {
        adopt(owner_->write, std::move(config), false);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an open result. */
    FileSession&& write(FileRwConfig&& config) && {
        return detail::fluent_temporary(static_cast<FileSession&>(*this).write(std::move(config)));
    }

    /**
     * Redirect the open to `path`.
     * An interior NUL is rejected because the host reads the path as a C string.
     * The session keeps a NUL-terminated copy until close.
     */
    FileSession& set_path(std::string_view path) & {
        if (path.find('\0') != std::string_view::npos) {
            throw std::invalid_argument("file path contains an interior NUL");
        }
        auto bytes = std::make_unique<char[]>(path.size() + 1);
        if (!path.empty()) {
            std::memcpy(bytes.get(), path.data(), path.size());
        }
        bytes[path.size()] = '\0';
        owner_->path.data = std::move(bytes);
        owner_->path.len = path.size();
        owner_->has_path = true;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an open result. */
    FileSession&& set_path(std::string_view path) && {
        return detail::fluent_temporary(static_cast<FileSession&>(*this).set_path(path));
    }

    /** Replace the open flags. The host sentinel -1 means leave them alone. */
    FileSession& set_flags(int flags) & {
        owner_->set_flags = flags;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an open result. */
    FileSession&& set_flags(int flags) && {
        return detail::fluent_temporary(static_cast<FileSession&>(*this).set_flags(flags));
    }

    /** Replace the create mode. Zero means leave the mode alone. */
    FileSession& set_mode(unsigned mode) & {
        owner_->set_mode = mode;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into an open result. */
    FileSession&& set_mode(unsigned mode) && {
        return detail::fluent_temporary(static_cast<FileSession&>(*this).set_mode(mode));
    }

private:
    friend class FileOpenResult;

    FileSession() = default;

    /**
     * Hand the wrapper to an open result.
     * The session destructor must not free it after this.
     */
    detail::file_owner* release() noexcept {
        detail::file_owner* owner = owner_;
        owner_ = nullptr;
        return owner;
    }

    void reset() noexcept {
        if (owner_ != nullptr) {
            detail::release_file_owner(owner_);
            owner_ = nullptr;
        }
    }

    /**
     * Move one pipeline onto the session.
     * An empty config clears that direction so the host skips it. The C
     * struct inside the copy points at the copy's own bytes.
     */
    static void adopt(std::unique_ptr<detail::file_rw>& dest, FileRwConfig config, bool reading) {
        if (!config.engaged()) {
            dest.reset();
            return;
        }
        auto rw = std::make_unique<detail::file_rw>();
        rw->prefix = detail::copy_file_bytes(config.prefix_);
        rw->suffix = detail::copy_file_bytes(config.suffix_);
        rw->patterns.reserve(config.patterns_.size());
        rw->owned.reserve(config.patterns_.size() * 2);
        for (const Pattern& pattern : config.patterns_) {
            detail::file_bytes needle = detail::copy_file_bytes(pattern.needle());
            detail::file_bytes replacement = detail::copy_file_bytes(pattern.replacement());
            qcontrol_file_pattern_t c_pattern{};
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
                               : reading                ? qcontrol_cpp_file_read_transform
                                                        : qcontrol_cpp_file_write_transform;
        dest = std::move(rw);
    }

    detail::file_owner* owner_ = nullptr;
};

/**
 * Result of `on_file_open`.
 * Pass and block decide the open and store nothing. `track` stores a user
 * object with no transforms. `session` stores a full `FileSession`.
 */
class FileOpenResult {
public:
    static FileOpenResult pass() { return FileOpenResult{QCONTROL_FILE_ACTION_PASS, 0, nullptr}; }

    /** Block with the host's default denial, EACCES. */
    static FileOpenResult block() { return FileOpenResult{QCONTROL_FILE_ACTION_BLOCK, EACCES, nullptr}; }

    static FileOpenResult block_errno(int err) {
        return FileOpenResult{QCONTROL_FILE_ACTION_BLOCK_ERRNO, err, nullptr};
    }

    /**
     * Store `value` and select the C state action.
     * Later read, write, and close callbacks on this file receive that object.
     * There is no path change and no transform.
     */
    template <class T>
    static FileOpenResult track(T value) {
        auto* owner = new detail::file_owner;
        try {
            owner->user = new T(std::move(value));
        } catch (...) {
            delete owner;
            throw;
        }
        owner->destroy_user = &detail::destroy_user_object<T>;
        owner->kind = QCONTROL_FILE_ACTION_STATE;
        return FileOpenResult{QCONTROL_FILE_ACTION_STATE, 0, owner};
    }

    /**
     * Select the C session action and take ownership of `session`.
     * The host reads the path, flags, mode, and transform config from it.
     * The argument is an rvalue because a session owns its wrapper and cannot
     * be copied.
     */
    static FileOpenResult session(FileSession&& session) {
        return FileOpenResult{QCONTROL_FILE_ACTION_SESSION, 0, session.release()};
    }

    FileOpenResult(FileOpenResult&& other) noexcept
        : type_(other.type_), errno_(other.errno_), owner_(other.owner_), published_(other.published_) {
        other.owner_ = nullptr;
        other.published_ = true;
    }

    FileOpenResult& operator=(FileOpenResult&& other) noexcept {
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

    FileOpenResult(const FileOpenResult&) = delete;
    FileOpenResult& operator=(const FileOpenResult&) = delete;

    ~FileOpenResult() { drop(); }

    /**
     * C result the host reads after `on_file_open` returns.
     * The first call publishes the session: the result no longer frees it,
     * because the host now owns the pointer until close.
     */
    qcontrol_file_action_t native() const {
        published_ = true;
        qcontrol_file_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_FILE_ACTION_BLOCK || type_ == QCONTROL_FILE_ACTION_BLOCK_ERRNO) {
            out.errno_val = errno_;
        } else if (type_ == QCONTROL_FILE_ACTION_STATE) {
            out.state = owner_;
        } else if (type_ == QCONTROL_FILE_ACTION_SESSION && owner_ != nullptr) {
            out.session.state = owner_;
            out.session.set_path = owner_->has_path ? owner_->path.data.get() : nullptr;
            out.session.set_flags = owner_->set_flags;
            out.session.set_mode = owner_->set_mode;
            out.session.read = owner_->read == nullptr ? nullptr : &owner_->read->config;
            out.session.write = owner_->write == nullptr ? nullptr : &owner_->write->config;
        }
        return out;
    }

private:
    FileOpenResult(qcontrol_file_action_type_t type, int err, detail::file_owner* owner) noexcept
        : type_(type), errno_(err), owner_(owner) {}

    void drop() noexcept {
        if (!published_ && owner_ != nullptr) {
            detail::release_file_owner(owner_);
        }
        owner_ = nullptr;
        published_ = true;
    }

    qcontrol_file_action_type_t type_ = QCONTROL_FILE_ACTION_PASS;
    int errno_ = 0;
    detail::file_owner* owner_ = nullptr;
    mutable bool published_ = false;
};

/**
 * Action spelling for `return qcontrol::track(value)`.
 * The target action type supplies `track`. Actions that cannot store state
 * do not accept it.
 */
template <class T>
struct track_t {
    T value;

    /**
     * Convert to an action that can store `T`.
     * The constraint is on the signature so an action without `track` is
     * rejected while checking the call, before the body is compiled.
     */
    template <class Action>
        requires requires { Action::track(std::move(value)); }
    operator Action() && {
        return Action::track(std::move(value));
    }
};

template <class T>
track_t<T> track(T value) {
    return track_t<T>{std::move(value)};
}

}  // namespace qcontrol

/**
 * Host entry for a read transform.
 * The session wrapper is the state pointer. The member itself lives on the
 * read config inside that wrapper.
 */
extern "C" inline qcontrol_file_action_t qcontrol_cpp_file_read_transform(void* state, qcontrol_file_ctx_t* ctx,
                                                                         qcontrol_buffer_t* buf) {
    return qcontrol::detail::run_file_transform(state, ctx, buf, true);
}

/** Host entry for a write transform. Same wrapper rule as the read entry. */
extern "C" inline qcontrol_file_action_t qcontrol_cpp_file_write_transform(void* state, qcontrol_file_ctx_t* ctx,
                                                                          qcontrol_buffer_t* buf) {
    return qcontrol::detail::run_file_transform(state, ctx, buf, false);
}

/**
 * Close entry used when the author did not register `on_file_close`.
 * The host only frees session memory by calling the close slot, so an open
 * that can return state still needs a function there.
 */
extern "C" inline void qcontrol_cpp_file_close_release(void* state, qcontrol_file_close_event_t*) {
    qcontrol::detail::release_file_owner(state);
}

#endif

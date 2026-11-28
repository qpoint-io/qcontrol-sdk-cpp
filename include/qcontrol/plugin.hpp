/**
 * @file qcontrol/plugin.hpp
 * @brief Plugin registration and the C boundary for the qcontrol C++ SDK.
 *
 * A plugin is one default-constructed object of the author's class. The
 * builder turns selected member functions into the function pointers of
 * `qcontrol_plugin`. Unregistered slots stay null. Exceptions stop here:
 * init and config become host status codes, and every other callback
 * becomes the pass action or a normal return.
 */
#ifndef QCONTROL_PLUGIN_HPP
#define QCONTROL_PLUGIN_HPP

#include <qcontrol/plugin.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "file.hpp"
#include "exec.hpp"
#include "net.hpp"
#include "http.hpp"
#include "stream.hpp"
#include "websocket.hpp"
#include "sse.hpp"
#include "netstat.hpp"

namespace qcontrol {

class Status;

namespace detail {
struct status_codes;
}

/**
 * Host status for `on_init` and `on_config`.
 *
 * Authors return `qcontrol::ok`. The other codes exist so a trampoline can
 * report a rejected config or a failed load. They are not values an author
 * can construct.
 */
class Status {
public:
    static const Status ok;

    constexpr int code() const noexcept { return code_; }

private:
    explicit constexpr Status(int code) noexcept : code_(code) {}

    int code_;

    friend struct detail::status_codes;
};

/**
 * Config was rejected. The message names a field and the reason.
 * It is copied into the host error buffer as status 1.
 */
class invalid_config : public std::runtime_error {
public:
    explicit invalid_config(std::string reason) : std::runtime_error(std::move(reason)) {}
};

namespace detail {

struct status_codes {
    static constexpr Status ok() noexcept { return Status{QCONTROL_CONFIG_OK}; }
    static constexpr Status invalid() noexcept { return Status{QCONTROL_CONFIG_INVALID}; }
    static constexpr Status failed() noexcept { return Status{2}; }
};

/**
 * A plugin name is a string literal the host prints in diagnostics.
 * An interior NUL would make that literal disagree with the bytes the
 * host walks, so registration rejects it before a descriptor exists.
 */
template <std::size_t N>
constexpr bool name_ok(const char (&name)[N]) noexcept {
    if (N == 0 || name[N - 1] != '\0') {
        return false;
    }
    for (std::size_t i = 0; i + 1 < N; ++i) {
        if (name[i] == '\0') {
            return false;
        }
    }
    return true;
}

/**
 * Fail the compile when a name literal contains an interior NUL.
 * A consteval throw is the failure: the bad literal never becomes a
 * descriptor name.
 */
template <std::size_t N>
consteval void reject_interior_nul(const char (&name)[N]) {
    if (!name_ok(name)) {
        throw "plugin name contains an interior NUL";
    }
}

struct copy_tag {};

inline constexpr int state_unset = 0;
inline constexpr int state_stateless = 1;
inline constexpr int state_stateful = 2;

/**
 * The first stateless observing callback locks the family to stateless.
 * A later one keeps that lock. An already stateful family is unchanged
 * so the caller can reject it.
 */
constexpr int as_stateless(int mode) noexcept {
    return mode == state_unset ? state_stateless : mode;
}

template <int Mode>
inline constexpr bool allows_stateless = Mode != state_stateful;

template <int Mode, class Current, class New>
inline constexpr bool allows_stateful =
    Mode != state_stateless && (Mode == state_unset || std::is_same_v<Current, New>);

inline constexpr std::uint64_t slot_init = 1ull << 0;
inline constexpr std::uint64_t slot_cleanup = 1ull << 1;
inline constexpr std::uint64_t slot_config = 1ull << 2;
inline constexpr std::uint64_t slot_file_open = 1ull << 3;
inline constexpr std::uint64_t slot_file_read = 1ull << 4;
inline constexpr std::uint64_t slot_file_write = 1ull << 5;
inline constexpr std::uint64_t slot_file_close = 1ull << 6;
inline constexpr std::uint64_t slot_file_op = 1ull << 7;
inline constexpr std::uint64_t slot_exec = 1ull << 8;
inline constexpr std::uint64_t slot_exec_stdin = 1ull << 9;
inline constexpr std::uint64_t slot_exec_stdout = 1ull << 10;
inline constexpr std::uint64_t slot_exec_stderr = 1ull << 11;
inline constexpr std::uint64_t slot_exec_exit = 1ull << 12;
inline constexpr std::uint64_t slot_net_connect = 1ull << 13;
inline constexpr std::uint64_t slot_net_accept = 1ull << 14;
inline constexpr std::uint64_t slot_net_tls = 1ull << 15;
inline constexpr std::uint64_t slot_net_domain = 1ull << 16;
inline constexpr std::uint64_t slot_net_protocol = 1ull << 17;
inline constexpr std::uint64_t slot_net_send = 1ull << 18;
inline constexpr std::uint64_t slot_net_recv = 1ull << 19;
inline constexpr std::uint64_t slot_net_close = 1ull << 20;
inline constexpr std::uint64_t slot_http_request = 1ull << 21;
inline constexpr std::uint64_t slot_http_request_body = 1ull << 22;
inline constexpr std::uint64_t slot_http_request_trailers = 1ull << 23;
inline constexpr std::uint64_t slot_http_request_done = 1ull << 24;
inline constexpr std::uint64_t slot_http_response = 1ull << 25;
inline constexpr std::uint64_t slot_http_response_body = 1ull << 26;
inline constexpr std::uint64_t slot_http_response_trailers = 1ull << 27;
inline constexpr std::uint64_t slot_http_response_done = 1ull << 28;
inline constexpr std::uint64_t slot_http_exchange_close = 1ull << 29;
inline constexpr std::uint64_t slot_ws_open = 1ull << 30;
inline constexpr std::uint64_t slot_ws_send = 1ull << 31;
inline constexpr std::uint64_t slot_ws_recv = 1ull << 32;
inline constexpr std::uint64_t slot_ws_close = 1ull << 33;
inline constexpr std::uint64_t slot_sse_open = 1ull << 34;
inline constexpr std::uint64_t slot_sse_event = 1ull << 35;
inline constexpr std::uint64_t slot_sse_close = 1ull << 36;
inline constexpr std::uint64_t slot_netstat = 1ull << 37;

template <class Method>
struct method_args {
    static constexpr std::size_t count = 0;
    using state = void;
};

template <class R, class C>
struct method_args<R (C::*)()> {
    static constexpr std::size_t count = 0;
    using state = void;
};

template <class R, class C>
struct method_args<R (C::*)() const> : method_args<R (C::*)()> {};

template <class R, class C, class A0, class... Rest>
struct method_args<R (C::*)(A0, Rest...)> {
    static constexpr std::size_t count = 1 + sizeof...(Rest);
    using state = std::remove_reference_t<A0>;
};

template <class R, class C, class A0, class... Rest>
struct method_args<R (C::*)(A0, Rest...) const> : method_args<R (C::*)(A0, Rest...)> {};

template <class Method>
using state_of = typename method_args<Method>::state;

template <class T, class Method>
inline constexpr bool is_init =
    std::is_same_v<Method, Status (T::*)(std::string_view)> ||
    std::is_same_v<Method, Status (T::*)(std::string_view) const>;

template <class T, class Method>
inline constexpr bool is_cleanup =
    std::is_same_v<Method, void (T::*)()> || std::is_same_v<Method, void (T::*)() const>;

template <class T, class Method, class Ret, class Event>
inline constexpr bool is_stateless =
    std::is_same_v<Method, Ret (T::*)(const Event&)> ||
    std::is_same_v<Method, Ret (T::*)(const Event&) const>;

template <class T, class Method, class Ret, class Event, class = void>
struct is_stateful : std::false_type {};

template <class T, class Method, class Ret, class Event>
struct is_stateful<T, Method, Ret, Event, std::enable_if_t<method_args<Method>::count == 2>>
    : std::bool_constant<
          std::is_same_v<Method, Ret (T::*)(state_of<Method>&, const Event&)> ||
          std::is_same_v<Method, Ret (T::*)(state_of<Method>&, const Event&) const>> {};

/**
 * Stateless callback whose event the author may edit.
 * `const Event&` still registers, for a callback that only reads.
 * `Event&` registers as well, so a callback that writes the host record
 * can say so in its signature. Read-only callbacks do not use this check.
 */
template <class T, class Method, class Ret, class Event>
inline constexpr bool is_stateless_mutable =
    is_stateless<T, Method, Ret, Event> || std::is_same_v<Method, Ret (T::*)(Event&)> ||
    std::is_same_v<Method, Ret (T::*)(Event&) const>;

/**
 * Stateful callback whose event the author may edit.
 * The state parameter stays a non-const reference. The event follows the
 * same pair of signatures as `is_stateless_mutable`.
 */
template <class T, class Method, class Ret, class Event, class = void>
struct is_stateful_mutable : std::false_type {};

template <class T, class Method, class Ret, class Event>
struct is_stateful_mutable<T, Method, Ret, Event, std::enable_if_t<method_args<Method>::count == 2>>
    : std::bool_constant<is_stateful<T, Method, Ret, Event>::value ||
                         std::is_same_v<Method, Ret (T::*)(state_of<Method>&, Event&)> ||
                         std::is_same_v<Method, Ret (T::*)(state_of<Method>&, Event&) const>> {};

/**
 * One author object for the life of the plugin.
 *
 * `std::call_once` covers construction only. The host may overlap the first
 * callbacks, and two of those callbacks must not each construct `T`. The
 * callback body itself is not locked: operational calls may run together.
 */
template <class T>
struct instance_slot {
    alignas(T) unsigned char storage[sizeof(T)];
    T* object = nullptr;
    std::once_flag once;

    T& get() {
        std::call_once(once, [this] { object = ::new (static_cast<void*>(storage)) T; });
        return *object;
    }

    void destroy() noexcept {
        if (object == nullptr) {
            return;
        }
        object->~T();
        object = nullptr;
    }
};

template <class T>
instance_slot<T>& plugin_instance() {
    static instance_slot<T> slot;
    return slot;
}

/**
 * Borrow the host config bytes for this callback.
 * A null record, a null pointer, or a zero length is an empty view.
 * The length is the host's length: the bytes are not C strings.
 */
inline std::string_view view_from(const qcontrol_string_view_t* config) {
    if (config == nullptr || config->data == nullptr || config->len == 0) {
        return {};
    }
    return std::string_view(config->data, config->len);
}

/**
 * Copy a failure reason into the host buffer.
 * The host reads a C string of at most `error_cap` bytes. A null buffer,
 * a zero cap, or missing text writes nothing and still lets the caller
 * return the status.
 */
inline void write_error(char* error, std::size_t error_cap, const char* text) {
    if (error == nullptr || error_cap == 0 || text == nullptr) {
        return;
    }
    const std::size_t available = error_cap - 1;
    std::size_t length = std::strlen(text);
    if (length > available) {
        length = available;
    }
    if (length > 0) {
        std::memcpy(error, text, length);
    }
    error[length] = '\0';
}

/**
 * Read an exception message without letting that read escape.
 * `what()` is part of the host error string. If the message itself
 * throws, the trampoline still returns a status instead of a new exception.
 */
template <class Ex>
const char* read_what(const Ex& exception) {
    try {
        return exception.what();
    } catch (...) {
        return nullptr;
    }
}

/**
 * Turn an action value into the C result for this callback.
 * Actions that know their C layout report it. Anything else becomes a
 * zeroed result, which the host reads as pass.
 */
template <class CReturn, class Action>
CReturn to_native(const Action& action) {
    if constexpr (requires { action.native(); }) {
        return action.native();
    } else {
        return CReturn{};
    }
}

/**
 * Call a value-returning member and convert its action.
 * A stateful method with no stored session is skipped: the host still
 * needs a pass result. Any throw from the member becomes that same pass.
 */
template <class T, class Method, class Event, class CEvent, class CReturn>
CReturn invoke_value(Method method, void* state, CEvent* event) {
    try {
        if constexpr (method_args<Method>::count == 2) {
            if (state == nullptr) {
                return CReturn{};
            }
        }
        T& self = plugin_instance<T>().get();
        Event view(event);
        if constexpr (method_args<Method>::count == 2) {
            using State = state_of<Method>;
            return to_native<CReturn>((self.*method)(*static_cast<State*>(state), view));
        } else {
            return to_native<CReturn>((self.*method)(view));
        }
    } catch (...) {
        return CReturn{};
    }
}

/**
 * Call a void member. The C callback has no result to report.
 * A missing session skips the member. A throw ends the callback normally.
 */
template <class T, class Method, class Event, class CEvent>
void invoke_void(Method method, void* state, CEvent* event) {
    try {
        if constexpr (method_args<Method>::count == 2) {
            if (state == nullptr) {
                return;
            }
        }
        T& self = plugin_instance<T>().get();
        Event view(event);
        if constexpr (method_args<Method>::count == 2) {
            using State = state_of<Method>;
            (self.*method)(*static_cast<State*>(state), view);
        } else {
            (self.*method)(view);
        }
    } catch (...) {
    }
}

/**
 * Install `on_init` or `on_config`.
 * Both use the host status codes. Init owns the plugin object: a throw
 * destroys it and the host will not call `on_cleanup`. Config leaves the
 * object in place so the author's earlier fields stay as they are.
 * `Slot` keeps this method pointer distinct from every other callback.
 */
template <std::uint64_t Slot, bool DestroyOnThrow, class T, class Method>
qcontrol_plugin_init_fn bind_status(Method method) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](const qcontrol_string_view_t* config, char* error, std::size_t error_cap) -> int {
        try {
            T& self = plugin_instance<T>().get();
            try {
                return (self.*saved)(view_from(config)).code();
            } catch (const invalid_config& rejected) {
                write_error(error, error_cap, read_what(rejected));
                if constexpr (DestroyOnThrow) {
                    plugin_instance<T>().destroy();
                }
                return status_codes::invalid().code();
            } catch (const std::exception& failure) {
                write_error(error, error_cap, read_what(failure));
                if constexpr (DestroyOnThrow) {
                    plugin_instance<T>().destroy();
                }
                return status_codes::failed().code();
            } catch (...) {
                if constexpr (DestroyOnThrow) {
                    plugin_instance<T>().destroy();
                }
                return status_codes::failed().code();
            }
        } catch (const std::exception& failure) {
            write_error(error, error_cap, read_what(failure));
            return status_codes::failed().code();
        } catch (...) {
            return status_codes::failed().code();
        }
    };
}

/**
 * Install `on_cleanup`, then destroy the plugin object.
 * The destructor runs even when the member throws, because the host
 * will not call this callback again.
 */
template <std::uint64_t Slot, class T, class Method>
qcontrol_plugin_cleanup_fn bind_cleanup(Method method) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return []() {
        try {
            (plugin_instance<T>().get().*saved)();
        } catch (...) {
        }
        plugin_instance<T>().destroy();
    };
}

/**
 * Install a callback that has no session pointer.
 * Open, connect, accept, exec, file-op, and the HTTP request entry
 * use this shape. The member is stateless.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent, class CReturn>
auto bind_event(Method method) -> CReturn (*)(CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](CEvent* event) -> CReturn {
        return invoke_value<T, Method, Event, CEvent, CReturn>(saved, nullptr, event);
    };
}

/**
 * Install an observing callback that may receive a session pointer.
 * The pointer is whatever the host stored. Registration does not create
 * it; a null pointer skips a stateful member.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent, class CReturn>
auto bind_state_event(Method method) -> CReturn (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) -> CReturn {
        return invoke_value<T, Method, Event, CEvent, CReturn>(saved, state, event);
    };
}

/**
 * Install an observing callback whose C result is void.
 * Close and done notifications use this shape.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent>
auto bind_void_event(Method method) -> void (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) {
        invoke_void<T, Method, Event, CEvent>(saved, state, event);
    };
}

/**
 * Install a file read or write callback that receives a session wrapper.
 * The host passes the wrapper allocated at open. The member receives the
 * user object inside it. A missing user object skips a stateful member.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent, class CReturn>
auto bind_file_state_event(Method method) -> CReturn (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) -> CReturn {
        void* user = nullptr;
        if (state != nullptr) {
            user = static_cast<file_owner*>(state)->user;
        }
        return invoke_value<T, Method, Event, CEvent, CReturn>(saved, user, event);
    };
}

/**
 * Install `on_file_close`, then free the session wrapper.
 * The author's member runs first, so it still sees the user object. A throw
 * from that member does not skip the free. A null wrapper means this file
 * was not tracked.
 */
template <std::uint64_t Slot, class T, class Method>
auto bind_file_close(Method method) -> void (*)(void*, qcontrol_file_close_event_t*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, qcontrol_file_close_event_t* event) {
        try {
            void* user = nullptr;
            if (state != nullptr) {
                user = static_cast<file_owner*>(state)->user;
            }
            if constexpr (method_args<Method>::count == 2) {
                if (user != nullptr) {
                    using State = state_of<Method>;
                    (plugin_instance<T>().get().*saved)(*static_cast<State*>(user), FileCloseEvent(event));
                }
            } else {
                (plugin_instance<T>().get().*saved)(FileCloseEvent(event));
            }
        } catch (...) {
        }
        release_file_owner(state);
    };
}

/**
 * Install an exec stream callback that receives a session wrapper.
 * The host passes the wrapper allocated at exec. The member receives the
 * user object inside it. A missing user object skips a stateful member.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent, class CReturn>
auto bind_exec_state_event(Method method) -> CReturn (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) -> CReturn {
        void* user = nullptr;
        if (state != nullptr) {
            user = static_cast<exec_owner*>(state)->user;
        }
        return invoke_value<T, Method, Event, CEvent, CReturn>(saved, user, event);
    };
}

/**
 * Install `on_exec_exit`, then free the session wrapper.
 * The author's member runs first. A throw from that member does not skip
 * the free. A null wrapper means this exec was not tracked.
 */
template <std::uint64_t Slot, class T, class Method>
auto bind_exec_exit(Method method) -> void (*)(void*, qcontrol_exec_exit_event_t*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, qcontrol_exec_exit_event_t* event) {
        try {
            void* user = nullptr;
            if (state != nullptr) {
                user = static_cast<exec_owner*>(state)->user;
            }
            if constexpr (method_args<Method>::count == 2) {
                if (user != nullptr) {
                    using State = state_of<Method>;
                    (plugin_instance<T>().get().*saved)(*static_cast<State*>(user), ExitEvent(event));
                }
            } else {
                (plugin_instance<T>().get().*saved)(ExitEvent(event));
            }
        } catch (...) {
        }
        release_exec_owner(state);
    };
}

/**
 * Install a net callback that receives a connection wrapper.
 * The host passes the wrapper allocated at connect or accept. The member
 * receives the user object inside it. A missing user object skips a stateful member.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent, class CReturn>
auto bind_net_state_event(Method method) -> CReturn (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) -> CReturn {
        void* user = nullptr;
        if (state != nullptr) {
            user = static_cast<net_owner*>(state)->user;
        }
        return invoke_value<T, Method, Event, CEvent, CReturn>(saved, user, event);
    };
}

/**
 * Install `on_net_close`, then free the connection wrapper.
 * The author's member runs first. A throw from that member does not skip
 * the free. A null wrapper means this connection was not tracked.
 */
template <std::uint64_t Slot, class T, class Method>
auto bind_net_close(Method method) -> void (*)(void*, qcontrol_net_close_event_t*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, qcontrol_net_close_event_t* event) {
        try {
            void* user = nullptr;
            if (state != nullptr) {
                user = static_cast<net_owner*>(state)->user;
            }
            if constexpr (method_args<Method>::count == 2) {
                if (user != nullptr) {
                    using State = state_of<Method>;
                    (plugin_instance<T>().get().*saved)(*static_cast<State*>(user), CloseEvent(event));
                }
            } else {
                (plugin_instance<T>().get().*saved)(CloseEvent(event));
            }
        } catch (...) {
        }
        release_net_owner(state);
    };
}

/**
 * Install an HTTP callback that receives an exchange wrapper.
 * The host passes the wrapper allocated at the request. The member receives
 * the user object inside it. A missing user object skips a stateful member.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent, class CReturn>
auto bind_http_state_event(Method method) -> CReturn (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) -> CReturn {
        void* user = nullptr;
        if (state != nullptr) {
            user = static_cast<http_owner*>(state)->user;
        }
        return invoke_value<T, Method, Event, CEvent, CReturn>(saved, user, event);
    };
}

/**
 * Install an HTTP done callback that receives an exchange wrapper.
 * The member sees the user object. This callback does not free the wrapper.
 * Exchange close is the HTTP callback that does.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent>
auto bind_http_void_event(Method method) -> void (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) {
        void* user = nullptr;
        if (state != nullptr) {
            user = static_cast<http_owner*>(state)->user;
        }
        invoke_void<T, Method, Event, CEvent>(saved, user, event);
    };
}

/**
 * Install `on_http_exchange_close`, then free the exchange wrapper.
 * The author's member runs first. A throw from that member does not skip
 * the free. A null wrapper means this exchange was not tracked.
 */
template <std::uint64_t Slot, class T, class Method>
auto bind_http_close(Method method) -> void (*)(void*, qcontrol_http_exchange_close_event_t*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, qcontrol_http_exchange_close_event_t* event) {
        try {
            void* user = nullptr;
            if (state != nullptr) {
                user = static_cast<http_owner*>(state)->user;
            }
            if constexpr (method_args<Method>::count == 2) {
                if (user != nullptr) {
                    using State = state_of<Method>;
                    (plugin_instance<T>().get().*saved)(*static_cast<State*>(user), HttpExchangeCloseEvent(event));
                }
            } else {
                (plugin_instance<T>().get().*saved)(HttpExchangeCloseEvent(event));
            }
        } catch (...) {
        }
        release_http_owner(state);
    };
}

/**
 * Install a WebSocket or SSE callback that receives a stream wrapper.
 * The member sees the user object inside it. A returned `track` replaces
 * that wrapper: the previous object is destroyed before this callback
 * returns the new one. Pass and block leave the previous object in place.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent>
auto bind_stream_state_event(Method method) -> qcontrol_stream_action_t (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) -> qcontrol_stream_action_t {
        void* user = nullptr;
        if (state != nullptr) {
            user = static_cast<stream_owner*>(state)->user;
        }
        qcontrol_stream_action_t action =
            invoke_value<T, Method, Event, CEvent, qcontrol_stream_action_t>(saved, user, event);
        if (action.type == QCONTROL_STREAM_ACTION_STATE && action.state != state) {
            release_stream_owner(state);
        }
        return action;
    };
}

/**
 * Install a stream close callback, then free the stream wrapper.
 * The author's member runs first. A throw from that member does not skip
 * the free. A null wrapper means this stream was not tracked.
 */
template <std::uint64_t Slot, class T, class Method, class Event, class CEvent>
auto bind_stream_close(Method method) -> void (*)(void*, CEvent*) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](void* state, CEvent* event) {
        try {
            void* user = nullptr;
            if (state != nullptr) {
                user = static_cast<stream_owner*>(state)->user;
            }
            if constexpr (method_args<Method>::count == 2) {
                if (user != nullptr) {
                    using State = state_of<Method>;
                    (plugin_instance<T>().get().*saved)(*static_cast<State*>(user), Event(event));
                }
            } else {
                (plugin_instance<T>().get().*saved)(Event(event));
            }
        } catch (...) {
        }
        release_stream_owner(state);
    };
}

/**
 * Install `on_netstat`. The host passes a borrowed batch and a count.
 * The member cannot block, and a throw stays inside the callback.
 */
template <std::uint64_t Slot, class T, class Method>
qcontrol_netstat_fn bind_netstat(Method method) {
    constexpr std::uint64_t slot = Slot;
    (void)slot;
    static Method saved = method;
    return [](const qcontrol_netstat_event_t* events, std::size_t count) {
        try {
            (plugin_instance<T>().get().*saved)(NetstatEvents{events, count});
        } catch (...) {
        }
    };
}

/**
 * Registration chain for one author type.
 *
 * Each `on_*` copies the descriptor, fills one C slot, and returns the
 * next chain. The slot bit makes a second registration of that callback
 * ill-formed. A family mode records whether its observing callbacks are
 * stateless or share one state type. `Slots` is the set of bits already
 * taken, so two chains that differ only by signature stay distinct types.
 */
template <class T, std::uint64_t Slots, int FileMode, class FileState, int ExecMode, class ExecState,
          int NetMode, class NetState, int HttpMode, class HttpState, int WsMode, class WsState,
          int SseMode, class SseState>
class basic_plugin {
public:
    template <std::size_t N>
    consteval explicit basic_plugin(const char (&name)[N]) {
        reject_interior_nul(name);
        desc_.version = QCONTROL_PLUGIN_VERSION;
        desc_.name = name;
    }

    /**
     * The C descriptor, including a close or exit slot when that family can
     * store a session. The host frees the session only by calling that slot.
     * A plugin that did not register it still needs the function, or the
     * session would leak. HTTP state is created by the request callback, so
     * its slot is `on_http_exchange_close`.
     */
    constexpr qcontrol_plugin_t descriptor() const noexcept {
        qcontrol_plugin_t out = desc_;
        if (out.on_file_open != nullptr && out.on_file_close == nullptr) {
            out.on_file_close = ::qcontrol_cpp_file_close_release;
        }
        if (out.on_exec != nullptr && out.on_exec_exit == nullptr) {
            out.on_exec_exit = ::qcontrol_cpp_exec_exit_release;
        }
        if ((out.on_net_connect != nullptr || out.on_net_accept != nullptr) && out.on_net_close == nullptr) {
            out.on_net_close = ::qcontrol_cpp_net_close_release;
        }
        if (out.on_http_request != nullptr && out.on_http_exchange_close == nullptr) {
            out.on_http_exchange_close = ::qcontrol_cpp_http_close_release;
        }
        if (out.on_websocket_open != nullptr && out.on_websocket_close == nullptr) {
            out.on_websocket_close = ::qcontrol_cpp_ws_close_release;
        }
        if (out.on_sse_open != nullptr && out.on_sse_close == nullptr) {
            out.on_sse_close = ::qcontrol_cpp_sse_close_release;
        }
        return out;
    }

    template <class Method>
    auto on_init(Method method) const
        requires(((Slots & slot_init) == 0) && is_init<T, Method>)
    {
        auto next = rebound<slot_init, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_init = bind_status<slot_init, true, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_config(Method method) const
        requires(((Slots & slot_config) == 0) && is_init<T, Method>)
    {
        auto next = rebound<slot_config, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_config = bind_status<slot_config, false, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_cleanup(Method method) const
        requires(((Slots & slot_cleanup) == 0) && is_cleanup<T, Method>)
    {
        auto next = rebound<slot_cleanup, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_cleanup = bind_cleanup<slot_cleanup, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_file_open(Method method) const
        requires(((Slots & slot_file_open) == 0) &&
                 is_stateless<T, Method, FileOpenResult, FileOpenEvent>)
    {
        auto next = rebound<slot_file_open, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_open =
            bind_event<slot_file_open, T, Method, FileOpenEvent, qcontrol_file_open_event_t,
                       qcontrol_file_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_file_read(Method method) const
        requires(((Slots & slot_file_read) == 0) &&
                 is_stateless<T, Method, FileAction, FileReadEvent> && allows_stateless<FileMode>)
    {
        auto next = rebound<slot_file_read, as_stateless(FileMode), FileState, ExecMode, ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_read =
            bind_state_event<slot_file_read, T, Method, FileReadEvent, qcontrol_file_read_event_t,
                             qcontrol_file_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_file_read(Method method) const
        requires(((Slots & slot_file_read) == 0) &&
                 is_stateful<T, Method, FileAction, FileReadEvent>::value &&
                 allows_stateful<FileMode, FileState, state_of<Method>>)
    {
        auto next = rebound<slot_file_read, state_stateful, state_of<Method>, ExecMode, ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_read =
            bind_file_state_event<slot_file_read, T, Method, FileReadEvent, qcontrol_file_read_event_t,
                                  qcontrol_file_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_file_write(Method method) const
        requires(((Slots & slot_file_write) == 0) &&
                 is_stateless<T, Method, FileAction, FileWriteEvent> && allows_stateless<FileMode>)
    {
        auto next = rebound<slot_file_write, as_stateless(FileMode), FileState, ExecMode, ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_write =
            bind_state_event<slot_file_write, T, Method, FileWriteEvent, qcontrol_file_write_event_t,
                             qcontrol_file_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_file_write(Method method) const
        requires(((Slots & slot_file_write) == 0) &&
                 is_stateful<T, Method, FileAction, FileWriteEvent>::value &&
                 allows_stateful<FileMode, FileState, state_of<Method>>)
    {
        auto next = rebound<slot_file_write, state_stateful, state_of<Method>, ExecMode, ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_write =
            bind_file_state_event<slot_file_write, T, Method, FileWriteEvent, qcontrol_file_write_event_t,
                                  qcontrol_file_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_file_close(Method method) const
        requires(((Slots & slot_file_close) == 0) &&
                 is_stateless<T, Method, void, FileCloseEvent> && allows_stateless<FileMode>)
    {
        auto next = rebound<slot_file_close, as_stateless(FileMode), FileState, ExecMode, ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_close = bind_file_close<slot_file_close, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_file_close(Method method) const
        requires(((Slots & slot_file_close) == 0) &&
                 is_stateful<T, Method, void, FileCloseEvent>::value &&
                 allows_stateful<FileMode, FileState, state_of<Method>>)
    {
        auto next = rebound<slot_file_close, state_stateful, state_of<Method>, ExecMode, ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_close = bind_file_close<slot_file_close, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_file_op(Method method) const
        requires(((Slots & slot_file_op) == 0) && is_stateless<T, Method, FileOpAction, FileOpEvent>)
    {
        auto next = rebound<slot_file_op, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_file_op =
            bind_event<slot_file_op, T, Method, FileOpEvent, qcontrol_file_op_event_t,
                       qcontrol_file_op_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec(Method method) const
        requires(((Slots & slot_exec) == 0) && is_stateless<T, Method, ExecResult, ExecEvent>)
    {
        auto next = rebound<slot_exec, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec = bind_event<slot_exec, T, Method, ExecEvent, qcontrol_exec_event_t,
                                        qcontrol_exec_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec_stdin(Method method) const
        requires(((Slots & slot_exec_stdin) == 0) &&
                 is_stateless<T, Method, ExecAction, StdinEvent> && allows_stateless<ExecMode>)
    {
        auto next = rebound<slot_exec_stdin, FileMode, FileState, as_stateless(ExecMode), ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_stdin =
            bind_state_event<slot_exec_stdin, T, Method, StdinEvent, qcontrol_exec_stdin_event_t,
                             qcontrol_exec_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec_stdin(Method method) const
        requires(((Slots & slot_exec_stdin) == 0) &&
                 is_stateful<T, Method, ExecAction, StdinEvent>::value &&
                 allows_stateful<ExecMode, ExecState, state_of<Method>>)
    {
        auto next = rebound<slot_exec_stdin, FileMode, FileState, state_stateful, state_of<Method>,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_stdin =
            bind_exec_state_event<slot_exec_stdin, T, Method, StdinEvent, qcontrol_exec_stdin_event_t,
                                  qcontrol_exec_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec_stdout(Method method) const
        requires(((Slots & slot_exec_stdout) == 0) &&
                 is_stateless<T, Method, ExecAction, StdoutEvent> && allows_stateless<ExecMode>)
    {
        auto next = rebound<slot_exec_stdout, FileMode, FileState, as_stateless(ExecMode), ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_stdout =
            bind_state_event<slot_exec_stdout, T, Method, StdoutEvent, qcontrol_exec_stdout_event_t,
                             qcontrol_exec_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec_stdout(Method method) const
        requires(((Slots & slot_exec_stdout) == 0) &&
                 is_stateful<T, Method, ExecAction, StdoutEvent>::value &&
                 allows_stateful<ExecMode, ExecState, state_of<Method>>)
    {
        auto next = rebound<slot_exec_stdout, FileMode, FileState, state_stateful, state_of<Method>,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_stdout =
            bind_exec_state_event<slot_exec_stdout, T, Method, StdoutEvent, qcontrol_exec_stdout_event_t,
                                  qcontrol_exec_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec_stderr(Method method) const
        requires(((Slots & slot_exec_stderr) == 0) &&
                 is_stateless<T, Method, ExecAction, StderrEvent> && allows_stateless<ExecMode>)
    {
        auto next = rebound<slot_exec_stderr, FileMode, FileState, as_stateless(ExecMode), ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_stderr =
            bind_state_event<slot_exec_stderr, T, Method, StderrEvent, qcontrol_exec_stderr_event_t,
                             qcontrol_exec_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec_stderr(Method method) const
        requires(((Slots & slot_exec_stderr) == 0) &&
                 is_stateful<T, Method, ExecAction, StderrEvent>::value &&
                 allows_stateful<ExecMode, ExecState, state_of<Method>>)
    {
        auto next = rebound<slot_exec_stderr, FileMode, FileState, state_stateful, state_of<Method>,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_stderr =
            bind_exec_state_event<slot_exec_stderr, T, Method, StderrEvent, qcontrol_exec_stderr_event_t,
                                  qcontrol_exec_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_exec_exit(Method method) const
        requires(((Slots & slot_exec_exit) == 0) &&
                 is_stateless<T, Method, void, ExitEvent> && allows_stateless<ExecMode>)
    {
        auto next = rebound<slot_exec_exit, FileMode, FileState, as_stateless(ExecMode), ExecState,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_exit = bind_exec_exit<slot_exec_exit, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_exec_exit(Method method) const
        requires(((Slots & slot_exec_exit) == 0) &&
                 is_stateful<T, Method, void, ExitEvent>::value &&
                 allows_stateful<ExecMode, ExecState, state_of<Method>>)
    {
        auto next = rebound<slot_exec_exit, FileMode, FileState, state_stateful, state_of<Method>,
                            NetMode, NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_exec_exit = bind_exec_exit<slot_exec_exit, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_net_connect(Method method) const
        requires(((Slots & slot_net_connect) == 0) &&
                 is_stateless<T, Method, ConnectResult, ConnectEvent>)
    {
        auto next = rebound<slot_net_connect, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_connect =
            bind_event<slot_net_connect, T, Method, ConnectEvent, qcontrol_net_connect_event_t,
                       qcontrol_net_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_accept(Method method) const
        requires(((Slots & slot_net_accept) == 0) &&
                 is_stateless<T, Method, AcceptResult, AcceptEvent>)
    {
        auto next = rebound<slot_net_accept, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_accept =
            bind_event<slot_net_accept, T, Method, AcceptEvent, qcontrol_net_accept_event_t,
                       qcontrol_net_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_tls(Method method) const
        requires(((Slots & slot_net_tls) == 0) &&
                 is_stateless<T, Method, NetPhaseAction, TlsEvent> && allows_stateless<NetMode>)
    {
        auto next = rebound<slot_net_tls, FileMode, FileState, ExecMode, ExecState, as_stateless(NetMode),
                            NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_tls =
            bind_state_event<slot_net_tls, T, Method, TlsEvent, qcontrol_net_tls_event_t,
                             qcontrol_net_phase_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_tls(Method method) const
        requires(((Slots & slot_net_tls) == 0) &&
                 is_stateful<T, Method, NetPhaseAction, TlsEvent>::value &&
                 allows_stateful<NetMode, NetState, state_of<Method>>)
    {
        auto next = rebound<slot_net_tls, FileMode, FileState, ExecMode, ExecState, state_stateful,
                            state_of<Method>, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_tls =
            bind_net_state_event<slot_net_tls, T, Method, TlsEvent, qcontrol_net_tls_event_t,
                                 qcontrol_net_phase_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_domain(Method method) const
        requires(((Slots & slot_net_domain) == 0) &&
                 is_stateless<T, Method, NetPhaseAction, DomainEvent> && allows_stateless<NetMode>)
    {
        auto next = rebound<slot_net_domain, FileMode, FileState, ExecMode, ExecState,
                            as_stateless(NetMode), NetState, HttpMode, HttpState, WsMode, WsState,
                            SseMode, SseState>();
        next.desc_.on_net_domain =
            bind_state_event<slot_net_domain, T, Method, DomainEvent, qcontrol_net_domain_event_t,
                             qcontrol_net_phase_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_domain(Method method) const
        requires(((Slots & slot_net_domain) == 0) &&
                 is_stateful<T, Method, NetPhaseAction, DomainEvent>::value &&
                 allows_stateful<NetMode, NetState, state_of<Method>>)
    {
        auto next = rebound<slot_net_domain, FileMode, FileState, ExecMode, ExecState, state_stateful,
                            state_of<Method>, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_domain =
            bind_net_state_event<slot_net_domain, T, Method, DomainEvent, qcontrol_net_domain_event_t,
                                 qcontrol_net_phase_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_protocol(Method method) const
        requires(((Slots & slot_net_protocol) == 0) &&
                 is_stateless<T, Method, NetPhaseAction, ProtocolEvent> && allows_stateless<NetMode>)
    {
        auto next = rebound<slot_net_protocol, FileMode, FileState, ExecMode, ExecState,
                            as_stateless(NetMode), NetState, HttpMode, HttpState, WsMode, WsState,
                            SseMode, SseState>();
        next.desc_.on_net_protocol =
            bind_state_event<slot_net_protocol, T, Method, ProtocolEvent, qcontrol_net_protocol_event_t,
                             qcontrol_net_phase_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_protocol(Method method) const
        requires(((Slots & slot_net_protocol) == 0) &&
                 is_stateful<T, Method, NetPhaseAction, ProtocolEvent>::value &&
                 allows_stateful<NetMode, NetState, state_of<Method>>)
    {
        auto next =
            rebound<slot_net_protocol, FileMode, FileState, ExecMode, ExecState, state_stateful,
                    state_of<Method>, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_protocol =
            bind_net_state_event<slot_net_protocol, T, Method, ProtocolEvent, qcontrol_net_protocol_event_t,
                                 qcontrol_net_phase_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_send(Method method) const
        requires(((Slots & slot_net_send) == 0) &&
                 is_stateless<T, Method, NetAction, SendEvent> && allows_stateless<NetMode>)
    {
        auto next = rebound<slot_net_send, FileMode, FileState, ExecMode, ExecState, as_stateless(NetMode),
                            NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_send =
            bind_state_event<slot_net_send, T, Method, SendEvent, qcontrol_net_send_event_t,
                             qcontrol_net_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_send(Method method) const
        requires(((Slots & slot_net_send) == 0) && is_stateful<T, Method, NetAction, SendEvent>::value &&
                 allows_stateful<NetMode, NetState, state_of<Method>>)
    {
        auto next = rebound<slot_net_send, FileMode, FileState, ExecMode, ExecState, state_stateful,
                            state_of<Method>, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_send =
            bind_net_state_event<slot_net_send, T, Method, SendEvent, qcontrol_net_send_event_t,
                                 qcontrol_net_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_recv(Method method) const
        requires(((Slots & slot_net_recv) == 0) &&
                 is_stateless<T, Method, NetAction, RecvEvent> && allows_stateless<NetMode>)
    {
        auto next = rebound<slot_net_recv, FileMode, FileState, ExecMode, ExecState, as_stateless(NetMode),
                            NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_recv =
            bind_state_event<slot_net_recv, T, Method, RecvEvent, qcontrol_net_recv_event_t,
                             qcontrol_net_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_recv(Method method) const
        requires(((Slots & slot_net_recv) == 0) && is_stateful<T, Method, NetAction, RecvEvent>::value &&
                 allows_stateful<NetMode, NetState, state_of<Method>>)
    {
        auto next = rebound<slot_net_recv, FileMode, FileState, ExecMode, ExecState, state_stateful,
                            state_of<Method>, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_recv =
            bind_net_state_event<slot_net_recv, T, Method, RecvEvent, qcontrol_net_recv_event_t,
                                 qcontrol_net_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_net_close(Method method) const
        requires(((Slots & slot_net_close) == 0) &&
                 is_stateless<T, Method, void, CloseEvent> && allows_stateless<NetMode>)
    {
        auto next = rebound<slot_net_close, FileMode, FileState, ExecMode, ExecState, as_stateless(NetMode),
                            NetState, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_close =
            bind_net_close<slot_net_close, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_net_close(Method method) const
        requires(((Slots & slot_net_close) == 0) &&
                 is_stateful<T, Method, void, CloseEvent>::value &&
                 allows_stateful<NetMode, NetState, state_of<Method>>)
    {
        auto next = rebound<slot_net_close, FileMode, FileState, ExecMode, ExecState, state_stateful,
                            state_of<Method>, HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_net_close =
            bind_net_close<slot_net_close, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_http_request(Method method) const
        requires(((Slots & slot_http_request) == 0) &&
                 is_stateless_mutable<T, Method, HttpRequestAction, HttpRequestEvent>)
    {
        auto next = rebound<slot_http_request, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_request =
            bind_event<slot_http_request, T, Method, HttpRequestEvent, qcontrol_http_request_event_t,
                       qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_request_body(Method method) const
        requires(((Slots & slot_http_request_body) == 0) &&
                 is_stateless_mutable<T, Method, HttpAction, HttpBodyEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_request_body, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_request_body =
            bind_state_event<slot_http_request_body, T, Method, HttpBodyEvent, qcontrol_http_body_event_t,
                             qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_request_body(Method method) const
        requires(((Slots & slot_http_request_body) == 0) &&
                 is_stateful_mutable<T, Method, HttpAction, HttpBodyEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_request_body, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_request_body =
            bind_http_state_event<slot_http_request_body, T, Method, HttpBodyEvent, qcontrol_http_body_event_t,
                                  qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_request_trailers(Method method) const
        requires(((Slots & slot_http_request_trailers) == 0) &&
                 is_stateless_mutable<T, Method, HttpAction, HttpTrailersEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_request_trailers, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_request_trailers =
            bind_state_event<slot_http_request_trailers, T, Method, HttpTrailersEvent,
                             qcontrol_http_trailers_event_t, qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_request_trailers(Method method) const
        requires(((Slots & slot_http_request_trailers) == 0) &&
                 is_stateful_mutable<T, Method, HttpAction, HttpTrailersEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_request_trailers, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_request_trailers =
            bind_http_state_event<slot_http_request_trailers, T, Method, HttpTrailersEvent,
                                  qcontrol_http_trailers_event_t, qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_request_done(Method method) const
        requires(((Slots & slot_http_request_done) == 0) &&
                 is_stateless<T, Method, void, HttpMessageDoneEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_request_done, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_request_done =
            bind_void_event<slot_http_request_done, T, Method, HttpMessageDoneEvent,
                            qcontrol_http_message_done_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_request_done(Method method) const
        requires(((Slots & slot_http_request_done) == 0) &&
                 is_stateful<T, Method, void, HttpMessageDoneEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_request_done, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_request_done =
            bind_http_void_event<slot_http_request_done, T, Method, HttpMessageDoneEvent,
                                 qcontrol_http_message_done_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response(Method method) const
        requires(((Slots & slot_http_response) == 0) &&
                 is_stateless_mutable<T, Method, HttpAction, HttpResponseEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_response, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response =
            bind_state_event<slot_http_response, T, Method, HttpResponseEvent,
                             qcontrol_http_response_event_t, qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response(Method method) const
        requires(((Slots & slot_http_response) == 0) &&
                 is_stateful_mutable<T, Method, HttpAction, HttpResponseEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_response, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response =
            bind_http_state_event<slot_http_response, T, Method, HttpResponseEvent,
                                  qcontrol_http_response_event_t, qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response_body(Method method) const
        requires(((Slots & slot_http_response_body) == 0) &&
                 is_stateless_mutable<T, Method, HttpAction, HttpBodyEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_response_body, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response_body =
            bind_state_event<slot_http_response_body, T, Method, HttpBodyEvent, qcontrol_http_body_event_t,
                             qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response_body(Method method) const
        requires(((Slots & slot_http_response_body) == 0) &&
                 is_stateful_mutable<T, Method, HttpAction, HttpBodyEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_response_body, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response_body =
            bind_http_state_event<slot_http_response_body, T, Method, HttpBodyEvent, qcontrol_http_body_event_t,
                                  qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response_trailers(Method method) const
        requires(((Slots & slot_http_response_trailers) == 0) &&
                 is_stateless_mutable<T, Method, HttpAction, HttpTrailersEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_response_trailers, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response_trailers =
            bind_state_event<slot_http_response_trailers, T, Method, HttpTrailersEvent,
                             qcontrol_http_trailers_event_t, qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response_trailers(Method method) const
        requires(((Slots & slot_http_response_trailers) == 0) &&
                 is_stateful_mutable<T, Method, HttpAction, HttpTrailersEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_response_trailers, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response_trailers =
            bind_http_state_event<slot_http_response_trailers, T, Method, HttpTrailersEvent,
                                  qcontrol_http_trailers_event_t, qcontrol_http_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response_done(Method method) const
        requires(((Slots & slot_http_response_done) == 0) &&
                 is_stateless<T, Method, void, HttpMessageDoneEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_response_done, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response_done =
            bind_void_event<slot_http_response_done, T, Method, HttpMessageDoneEvent,
                            qcontrol_http_message_done_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_response_done(Method method) const
        requires(((Slots & slot_http_response_done) == 0) &&
                 is_stateful<T, Method, void, HttpMessageDoneEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_response_done, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_response_done =
            bind_http_void_event<slot_http_response_done, T, Method, HttpMessageDoneEvent,
                                 qcontrol_http_message_done_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_http_exchange_close(Method method) const
        requires(((Slots & slot_http_exchange_close) == 0) &&
                 is_stateless<T, Method, void, HttpExchangeCloseEvent> && allows_stateless<HttpMode>)
    {
        auto next = rebound<slot_http_exchange_close, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, as_stateless(HttpMode), HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_exchange_close =
            bind_http_close<slot_http_exchange_close, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_http_exchange_close(Method method) const
        requires(((Slots & slot_http_exchange_close) == 0) &&
                 is_stateful<T, Method, void, HttpExchangeCloseEvent>::value &&
                 allows_stateful<HttpMode, HttpState, state_of<Method>>)
    {
        auto next = rebound<slot_http_exchange_close, FileMode, FileState, ExecMode, ExecState, NetMode,
                            NetState, state_stateful, state_of<Method>, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_http_exchange_close =
            bind_http_close<slot_http_exchange_close, T, Method>(method);
        return next;
    }

    template <class Method>
    auto on_websocket_open(Method method) const
        requires(((Slots & slot_ws_open) == 0) &&
                 is_stateless<T, Method, StreamAction, WebSocketOpenEvent>)
    {
        auto next = rebound<slot_ws_open, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_websocket_open =
            bind_event<slot_ws_open, T, Method, WebSocketOpenEvent, qcontrol_websocket_open_event_t,
                       qcontrol_stream_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_websocket_send(Method method) const
        requires(((Slots & slot_ws_send) == 0) &&
                 is_stateless_mutable<T, Method, StreamAction, WebSocketMessageEvent> && allows_stateless<WsMode>)
    {
        auto next = rebound<slot_ws_send, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, as_stateless(WsMode), WsState, SseMode, SseState>();
        next.desc_.on_websocket_send =
            bind_stream_state_event<slot_ws_send, T, Method, WebSocketMessageEvent,
                                    qcontrol_websocket_message_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_websocket_send(Method method) const
        requires(((Slots & slot_ws_send) == 0) &&
                 is_stateful_mutable<T, Method, StreamAction, WebSocketMessageEvent>::value &&
                 allows_stateful<WsMode, WsState, state_of<Method>>)
    {
        auto next = rebound<slot_ws_send, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, state_stateful, state_of<Method>, SseMode, SseState>();
        next.desc_.on_websocket_send =
            bind_stream_state_event<slot_ws_send, T, Method, WebSocketMessageEvent,
                                    qcontrol_websocket_message_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_websocket_recv(Method method) const
        requires(((Slots & slot_ws_recv) == 0) &&
                 is_stateless_mutable<T, Method, StreamAction, WebSocketMessageEvent> && allows_stateless<WsMode>)
    {
        auto next = rebound<slot_ws_recv, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, as_stateless(WsMode), WsState, SseMode, SseState>();
        next.desc_.on_websocket_recv =
            bind_stream_state_event<slot_ws_recv, T, Method, WebSocketMessageEvent,
                                    qcontrol_websocket_message_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_websocket_recv(Method method) const
        requires(((Slots & slot_ws_recv) == 0) &&
                 is_stateful_mutable<T, Method, StreamAction, WebSocketMessageEvent>::value &&
                 allows_stateful<WsMode, WsState, state_of<Method>>)
    {
        auto next = rebound<slot_ws_recv, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, state_stateful, state_of<Method>, SseMode, SseState>();
        next.desc_.on_websocket_recv =
            bind_stream_state_event<slot_ws_recv, T, Method, WebSocketMessageEvent,
                                    qcontrol_websocket_message_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_websocket_close(Method method) const
        requires(((Slots & slot_ws_close) == 0) &&
                 is_stateless<T, Method, void, WebSocketCloseEvent> && allows_stateless<WsMode>)
    {
        auto next = rebound<slot_ws_close, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, as_stateless(WsMode), WsState, SseMode, SseState>();
        next.desc_.on_websocket_close =
            bind_stream_close<slot_ws_close, T, Method, WebSocketCloseEvent, qcontrol_websocket_close_event_t>(
                method);
        return next;
    }

    template <class Method>
    auto on_websocket_close(Method method) const
        requires(((Slots & slot_ws_close) == 0) &&
                 is_stateful<T, Method, void, WebSocketCloseEvent>::value &&
                 allows_stateful<WsMode, WsState, state_of<Method>>)
    {
        auto next = rebound<slot_ws_close, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, state_stateful, state_of<Method>, SseMode, SseState>();
        next.desc_.on_websocket_close =
            bind_stream_close<slot_ws_close, T, Method, WebSocketCloseEvent, qcontrol_websocket_close_event_t>(
                method);
        return next;
    }

    template <class Method>
    auto on_sse_open(Method method) const
        requires(((Slots & slot_sse_open) == 0) && is_stateless<T, Method, StreamAction, SseOpenEvent>)
    {
        auto next = rebound<slot_sse_open, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_sse_open =
            bind_event<slot_sse_open, T, Method, SseOpenEvent, qcontrol_sse_open_event_t,
                       qcontrol_stream_action_t>(method);
        return next;
    }

    template <class Method>
    auto on_sse_event(Method method) const
        requires(((Slots & slot_sse_event) == 0) &&
                 is_stateless_mutable<T, Method, StreamAction, SseEvent> && allows_stateless<SseMode>)
    {
        auto next = rebound<slot_sse_event, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, as_stateless(SseMode), SseState>();
        next.desc_.on_sse_event =
            bind_stream_state_event<slot_sse_event, T, Method, SseEvent, qcontrol_sse_event_record_t>(method);
        return next;
    }

    template <class Method>
    auto on_sse_event(Method method) const
        requires(((Slots & slot_sse_event) == 0) &&
                 is_stateful_mutable<T, Method, StreamAction, SseEvent>::value &&
                 allows_stateful<SseMode, SseState, state_of<Method>>)
    {
        auto next = rebound<slot_sse_event, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, state_stateful, state_of<Method>>();
        next.desc_.on_sse_event =
            bind_stream_state_event<slot_sse_event, T, Method, SseEvent, qcontrol_sse_event_record_t>(method);
        return next;
    }

    template <class Method>
    auto on_sse_close(Method method) const
        requires(((Slots & slot_sse_close) == 0) &&
                 is_stateless<T, Method, void, SseCloseEvent> && allows_stateless<SseMode>)
    {
        auto next = rebound<slot_sse_close, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, as_stateless(SseMode), SseState>();
        next.desc_.on_sse_close =
            bind_stream_close<slot_sse_close, T, Method, SseCloseEvent, qcontrol_sse_close_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_sse_close(Method method) const
        requires(((Slots & slot_sse_close) == 0) &&
                 is_stateful<T, Method, void, SseCloseEvent>::value &&
                 allows_stateful<SseMode, SseState, state_of<Method>>)
    {
        auto next = rebound<slot_sse_close, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, state_stateful, state_of<Method>>();
        next.desc_.on_sse_close =
            bind_stream_close<slot_sse_close, T, Method, SseCloseEvent, qcontrol_sse_close_event_t>(method);
        return next;
    }

    template <class Method>
    auto on_netstat(Method method) const
        requires(((Slots & slot_netstat) == 0) && is_stateless<T, Method, void, NetstatEvents>)
    {
        auto next = rebound<slot_netstat, FileMode, FileState, ExecMode, ExecState, NetMode, NetState,
                            HttpMode, HttpState, WsMode, WsState, SseMode, SseState>();
        next.desc_.on_netstat = bind_netstat<slot_netstat, T, Method>(method);
        return next;
    }

private:
    template <class U, std::uint64_t FriendSlots, int FriendFileMode, class FriendFileState,
              int FriendExecMode, class FriendExecState, int FriendNetMode, class FriendNetState,
              int FriendHttpMode, class FriendHttpState, int FriendWsMode, class FriendWsState,
              int FriendSseMode, class FriendSseState>
    friend class basic_plugin;

    basic_plugin(copy_tag, const qcontrol_plugin_t& desc) noexcept : desc_(desc) {}

    /**
     * Copy this descriptor into the next chain type.
     * The next type records the new slot bit and any family mode change.
     * The private constructor keeps that copy on the registration path.
     */
    template <std::uint64_t Bit, int FM, class FS, int EM, class ES, int NM, class NS, int HM, class HS,
              int WM, class WS, int SM, class SS>
    auto rebound() const {
        using Next = basic_plugin<T, Slots | Bit, FM, FS, EM, ES, NM, NS, HM, HS, WM, WS, SM, SS>;
        return Next{copy_tag{}, desc_};
    }

    qcontrol_plugin_t desc_{};
};

}  // namespace detail

inline constexpr Status Status::ok = detail::status_codes::ok();
inline constexpr Status ok = Status::ok;

/**
 * Action spelling for `return qcontrol::pass`.
 * The target action type supplies the C value.
 */
struct pass_t {
    template <class Action>
    operator Action() const {
        return Action::pass();
    }
};

/** Action spelling for `return qcontrol::block`. */
struct block_t {
    template <class Action>
    operator Action() const {
        return Action::block();
    }
};

/** Action spelling for `return qcontrol::block_errno(err)`. */
struct block_errno_t {
    int err;

    template <class Action>
    operator Action() const {
        return Action::block_errno(err);
    }
};

inline constexpr pass_t pass{};
inline constexpr block_t block{};

inline block_errno_t block_errno(int err) { return block_errno_t{err}; }

template <class T>
using plugin = detail::basic_plugin<T, 0, detail::state_unset, void, detail::state_unset, void,
                                     detail::state_unset, void, detail::state_unset, void,
                                     detail::state_unset, void, detail::state_unset, void>;

}  // namespace qcontrol

/**
 * Define the one `qcontrol_plugin` symbol the host loads.
 *
 * The builder expression is the registration chain. On Windows the export
 * attribute puts `qcontrol_plugin` in the PE export table.
 */
#if defined(_WIN32)
#define QCONTROL_DLLEXPORT __declspec(dllexport)
#else
#define QCONTROL_DLLEXPORT __attribute__((visibility("default")))
#endif

#define QCONTROL_EXPORT(builder) \
    extern "C" QCONTROL_DLLEXPORT const ::qcontrol_plugin_t qcontrol_plugin = (builder).descriptor()

#endif

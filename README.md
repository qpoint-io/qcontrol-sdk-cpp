# Qcontrol C++ SDK

Intercept. Observe. Transform. Build secure sandboxes for AI agents and control any application from the inside.

---

**Overview:** [Introduction](#introduction) · [What Can You Build?](#what-can-you-build) · [Quick Start](#quick-start) · [Core Concepts](#core-concepts) · [Examples](#examples)

**API Reference:** [File Operations](#file-operations) · [Exec Operations](#exec-operations) · [Network Operations](#network-operations) · [HTTP Operations](#http-operations) · [SSE Operations](#sse-operations) · [WebSocket Operations](#websocket-operations) · [Netstat](#netstat) · [Configuration](#configuration)

**Development:** [Building Plugins](#building-plugins) · [Running Plugins](#running-plugins) · [Environment Variables](#environment-variables)

---

## Introduction

The Qcontrol C++ SDK lets you build plugins that hook directly into system calls and host-backed protocol surfaces, giving you precise control over host-observed file, process, network, and HTTP surfaces.

This makes Qcontrol ideal for building **AI agent sandboxes and runtimes**. As agents gain autonomy to read files, execute commands, and make network requests, you need visibility and control at the syscall level. Qcontrol gives you that:

- **Intercept file operations** — See every open, read, write, and close. Block access to sensitive paths or transform data as it flows through.
- **Intercept exec operations** — Monitor process spawning, modify arguments, capture stdin/stdout/stderr.
- **Intercept network operations** — Watch connections form, inspect send/recv traffic, detect TLS and protocols.
- **Intercept HTTP operations** — Inspect normalized request/response metadata, edit headers inline, and rewrite buffered bodies through host-backed HTTP callbacks.
- **Intercept stream protocols above HTTP** — Observe parsed SSE records and logical WebSocket messages with shared connection/exchange correlation.
- **Observe socket inventory** — Read netstat batches the host delivers for the process.

Your plugins load in qcontrol host processes (qproxy, qmcp). Observe silently, block operations, or transform data on host-backed event paths.

The SDK is a header-only C++20 wrapper around the C plugin ABI. You write an ordinary class. The headers turn selected member functions into the C function pointers the host calls. There is no SDK library to link.

Add `sdk/cpp/include` to the compiler's include path and include the umbrella header:

```cpp
#include <qcontrol/plugin.hpp>
```

Do not point the compiler at `sdk/c`. The public C headers are already copied into `sdk/cpp/include`, beside the C++ headers. `qcontrol/plugin.h` is the C ABI and `qcontrol/plugin.hpp` is the C++ wrapper. This package does not require CMake, pkg-config, or an install prefix.

`plugin.hpp` includes the domain headers (file, exec, network, HTTP, SSE, WebSocket, and netstat). The logger is separate: `#include <qcontrol/log.hpp>`. `qcontrol/qcontrol.hpp` includes every header, including the logger.

The host loads the C symbol `qcontrol_plugin` from the shared library. `QCONTROL_EXPORT` defines that symbol. On Windows the macro also exports it from the DLL.

## What Can You Build?

| Category | What You Can Do | Example Plugin |
|----------|-----------------|----------------|
| **AI Agent Sandboxes** | Constrain file access, limit network destinations, audit all agent actions | [access-control](examples/access-control/) |
| **Agent Runtimes** | Build secure execution environments with fine-grained syscall control | [file-logger](examples/file-logger/) |
| **Security** | Enforce allowlists, block sensitive paths, create application sandboxes | [access-control](examples/access-control/) |
| **Observability** | Trace all I/O, log syscalls, build audit trails, count bytes | [file-logger](examples/file-logger/), [byte-counter](examples/byte-counter/) |
| **Compliance** | Redact PII from output, mask credentials, filter sensitive data | [content-filter](examples/content-filter/) |
| **Development** | Mock file systems, inject test data, transform formats on the fly | [text-transform](examples/text-transform/) |
| **HTTP Governance** | Observe exchanges, normalize headers, rewrite API responses inline | [http-logger](examples/http-logger/), [http-rewrite](examples/http-rewrite/) |
| **Streaming APIs** | Observe or rewrite SSE events and logical WebSocket messages | [sse-rewrite](examples/sse-rewrite/), [websocket-rewrite](examples/websocket-rewrite/) |
| **Connection inventory** | Count the socket events in each netstat batch | [netstat-observe](examples/netstat-observe/) |

## Quick Start

A plugin that logs every file open:

```cpp
#include <qcontrol/plugin.hpp>

#include <iostream>

struct Hello {
    qcontrol::FileOpenResult on_file_open(const qcontrol::FileOpenEvent& event) const {
        std::cerr << "open: " << event.path() << '\n';
        return qcontrol::pass;
    }
};

QCONTROL_EXPORT(qcontrol::plugin<Hello>("hello-plugin").on_file_open(&Hello::on_file_open));
```

The name passed to `plugin<T>` is a string literal. It is stored as the descriptor's `name` and must contain no interior NUL. `T` is default-constructible. The class does not inherit a plugin base. Member callbacks may be `const` when they do not mutate the plugin.

Build a shared library using the compiler command in [Building Plugins](#building-plugins), then list it in a behavior's `plugins` in `config.yaml`:

```yaml
behaviors:
  hello:
    file:
      enabled: true
    plugins:
      - name: hello-plugin
        path: /absolute/path/to/libhello_plugin.so
```

A behavior that loads a path plugin states the surfaces it uses; this plugin hooks file opens, so the behavior sets `file.enabled`.

Select that behavior when you run a command:

```bash
qcontrol run --behavior hello -- cat /etc/passwd
```

That's it. Your plugin now intercepts every file open in the instrumented process.

## Core Concepts

### Hooks

Qcontrol intercepts operations at four levels, plus netstat batches:

| Domain | Operations | Status |
|--------|------------|--------|
| **File** | open, read, write, close | Implemented in the native run/tap host |
| **Exec** | spawn, stdin, stdout, stderr, exit | Implemented by the explicit exec host |
| **Network** | connect, accept, send, recv, close | Implemented by the proxy-backed run path |
| **HTTP** | request, request body, request trailers, request done, response, response body, response trailers, response done, exchange close | Implemented by the proxy-backed run path |
| **Netstat** | socket inventory batches | Delivered by a host that emits netstat events |

A callback you do not register stays a null function pointer. The host uses null to decide that the plugin does not take part in that operation.

### Actions

Every callback that can decide returns an action. The spellings `pass`, `block`, and `block_errno` convert to the action type of the callback that returns them:

```cpp
// Let the operation proceed normally
return qcontrol::pass;

// Block with EACCES
return qcontrol::block;

// Block with a specific errno. File, exec, and net only.
return qcontrol::block_errno(ENOENT);

// Track an object for this file, with no transforms
return qcontrol::track(MyState{});

// Intercept and transform
return qcontrol::FileOpenResult::session(
    qcontrol::FileSession::build()
        .state(MyState{})
        .read(qcontrol::FileRwConfig{}.prefix("[LOG] ")));
```

HTTP and stream `block` end the exchange or stream. They do not take an errno. Where the host has a body-scheduling field, `with_body_mode` carries `BodyMode`. The default is `BodyMode::keep`.

An operational callback that throws is caught at the C boundary. The SDK returns the pass action for that callback. `on_init` and `on_config` report the failure instead: see [Configuration](#configuration).

### Sessions

Sessions are where Qcontrol gets powerful. Return a session from your open or connect callback to configure automatic transforms:

```cpp
return qcontrol::FileOpenResult::session(
    qcontrol::FileSession::build()
        .state(MyState{})
        .read(qcontrol::FileRwConfig{}
                  .prefix("[LOG] ")            // Prepend to every read
                  .suffix("\n")                // Append to every read
                  .replace("password", "********")
                  .replace("api_key", "[HIDDEN]")
                  .transform(&MyPlugin::on_transform)));
```

**Transform pipeline:** `prefix` → `replace` → `transform` → `suffix`

Build a config or a session as a temporary. A method on a temporary returns an rvalue, so the chain moves into `read`, `write`, `send`, `recv`, `set_stdin`, `set_stdout`, or `set_stderr`. A method on a named object returns that same object and edits it in place. Configs and sessions are move-only.

`track(value)` and a session's `state(value)` move `value` into storage the SDK owns. Later callbacks in that family receive `T&`. The plugin does not `delete` that object. The SDK destroys it after the family's close or exit callback.

### Progressive Examples

**Observe** — Log operations without affecting them:

```cpp
qcontrol::FileOpenResult on_file_open(const qcontrol::FileOpenEvent& event) const {
    std::cerr << "open(" << event.path() << ") = " << event.result() << '\n';
    return qcontrol::pass;  // No interception
}
```

**Block** — Deny access to specific paths:

```cpp
qcontrol::FileOpenResult on_file_open(const qcontrol::FileOpenEvent& event) const {
    if (event.path().starts_with("/tmp/secret")) {
        return qcontrol::block;  // EACCES
    }
    return qcontrol::pass;
}
```

**Transform** — Modify data in transit:

```cpp
qcontrol::FileOpenResult on_file_open(const qcontrol::FileOpenEvent& event) const {
    if (event.path().ends_with(".log")) {
        return qcontrol::FileOpenResult::session(
            qcontrol::FileSession::build().read(
                qcontrol::FileRwConfig{}.replace("ERROR", "[REDACTED]")));
    }
    return qcontrol::pass;
}
```

Borrowed views are valid only for the callback that received them. `path()` and the other field methods return `std::string_view` over the host's exact bytes, which may contain an interior NUL or invalid UTF-8. A method whose name ends in `_utf8` returns `std::optional<std::string_view>` and is empty when the bytes are not UTF-8. Copy anything you keep.

## Examples

| Plugin | Description | Key Concepts |
|--------|-------------|--------------|
| [file-logger](examples/file-logger/) | Logs all file operations to `/tmp/qcontrol.log` | Basic callbacks, Logger utility |
| [access-control](examples/access-control/) | Blocks access to `/tmp/secret*` paths | Blocking with `qcontrol::block` |
| [byte-counter](examples/byte-counter/) | Tracks total bytes read and written | State tracking with `qcontrol::track` |
| [content-filter](examples/content-filter/) | Redacts "password" and "secret" from reads | Sessions with pattern replacement |
| [text-transform](examples/text-transform/) | Uppercases, ROT13s, or brackets file reads | Custom transform functions |
| [exec-logger](examples/exec-logger/) | Logs process spawns and exits | Exec API |
| [net-logger](examples/net-logger/) | Logs network connections and traffic | Network API |
| [net-transform](examples/net-transform/) | Rewrites plaintext network traffic | Network transform configuration |
| [http-logger](examples/http-logger/) | Logs structured HTTP exchange lifecycle events | HTTP callbacks, per-exchange state |
| [http-rewrite](examples/http-rewrite/) | Rewrites JSON responses with inline head and body edits | Buffered body scheduling, mutable headers |
| [sse-rewrite](examples/sse-rewrite/) | Rewrites parsed SSE events on one response stream | SSE callbacks and stream state |
| [websocket-rewrite](examples/websocket-rewrite/) | Rewrites logical WebSocket text in both directions | WebSocket message mutation |
| [netstat-observe](examples/netstat-observe/) | Counts netstat events in each batch | `on_netstat` |

## File Operations

File operations are fully implemented. Use these to observe, block, or transform file I/O.

### Callbacks

| Callback | Signature | Phase | Purpose |
|----------|-----------|-------|---------|
| `on_file_open` | `FileOpenResult (const FileOpenEvent&)` | After open()/openat() | Decide interception |
| `on_file_read` | `FileAction (State&, const FileReadEvent&)` | After read() | Observe or block |
| `on_file_write` | `FileAction (State&, const FileWriteEvent&)` | Before write() | Observe or block |
| `on_file_close` | `void (State&, const FileCloseEvent&)` | After close() | Cleanup state |
| `on_file_op` | `FileOpAction (const FileOpEvent&)` | Path operations outside the fd stream lifecycle | Allow or deny metadata / mutation operations |

`State` is the type you stored with `track` or `session.state` from `on_file_open`. Omit that parameter when the file family has no state. Register the member with `.on_file_open(&T::method)` and the matching `on_file_*` methods. Every stateful file callback uses that same state type.

### Events

**FileOpenEvent** — passed to `on_file_open`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `path()` | `std::string_view` | File path being opened |
| `path_utf8()` | `std::optional<std::string_view>` | `path()` when those bytes are UTF-8 |
| `flags()` | `int` | Open flags (O_RDONLY, O_WRONLY, etc.) |
| `mode()` | `unsigned` | File mode (for O_CREAT) |
| `result()` | `int` | Result fd on success, `-errno` on failure |
| `succeeded()` | `bool` | Whether open succeeded (`result >= 0`) |
| `fd()` | `std::optional<int>` | File descriptor if the open succeeded |

**FileReadEvent** — passed to `on_file_read`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `fd()` | `int` | File descriptor |
| `count()` | `std::size_t` | Requested byte count |
| `result()` | `std::int64_t` | Bytes read or `-errno` |
| `data()` | `std::span<const std::byte>` | Bytes actually read. Empty when the read failed |

**FileWriteEvent** — passed to `on_file_write`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `fd()` | `int` | File descriptor |
| `count()` | `std::size_t` | Byte count to write |
| `result()` | `std::int64_t` | Bytes written or `-errno` |
| `data()` | `std::span<const std::byte>` | Bytes the process asked to write |

**FileCloseEvent** — passed to `on_file_close`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `fd()` | `int` | File descriptor |
| `result()` | `int` | Result (0 or `-errno`) |
| `succeeded()` | `bool` | Whether close succeeded (`result == 0`) |

**FileOpEvent** — passed to `on_file_op`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `kind()` | `FileOpKind` | `access`, `stat`, `readlink`, `opendir`, `rename`, `unlink`, `mkdir`, `rmdir`, `link`, `symlink`, `chmod`, or `chown` |
| `policy_class()` | `FilePolicyClass` | `read` or `write` |
| `path()` | `std::string_view` | Primary path argument |
| `path_utf8()` | `std::optional<std::string_view>` | `path()` when those bytes are UTF-8 |
| `secondary_path()` | `std::string_view` | Secondary path for rename, link, or symlink. Empty when the operation has one path |
| `secondary_path_utf8()` | `std::optional<std::string_view>` | `secondary_path()` when those bytes are UTF-8 |
| `dirfd()` | `int` | Primary-path `dirfd` for `*at`-style operations, or `-1` |
| `secondary_dirfd()` | `int` | Secondary-path `dirfd` for two-path `*at` operations, or `-1` |
| `at_flags()` | `int` | `AT_*` flags or `0` |
| `result()` | `int` | Result (0 or `-errno`) |
| `succeeded()` | `bool` | Whether the operation succeeded |

### Actions

**FileOpenResult** — return from `on_file_open`:

| Spelling | Description |
|----------|-------------|
| `qcontrol::pass` | No interception, continue normally |
| `qcontrol::block` | Block with EACCES |
| `qcontrol::block_errno(int)` | Block with a specific errno |
| `qcontrol::track(value)` | Track state only, no transforms |
| `FileOpenResult::session(FileSession)` | Intercept with a transform config |

**FileAction** — return from `on_file_read`, `on_file_write`, and a file transform: `pass`, `block`, `block_errno`.

**FileOpAction** — return from `on_file_op`: `pass`, `block`, `block_errno`.

`block` from `on_file_open` asks the host to close the fd and fail the caller's `open`. The open has already completed when the callback runs. `pass` from `on_file_open` means the host does not deliver the later read, write, and close callbacks for that file.

### Sessions and Transforms

Return a `FileSession` from `on_file_open` to configure read and write transforms:

```cpp
qcontrol::FileOpenResult on_file_open(const qcontrol::FileOpenEvent& event) {
    if (!event.succeeded()) {
        return qcontrol::pass;
    }

    return qcontrol::FileOpenResult::session(
        qcontrol::FileSession::build()
            .state(MyState{})                          // Optional: custom state
            .read(qcontrol::FileRwConfig{}             // Optional: read transform
                      .prefix("[LOG] ")
                      .suffix("\n")
                      .replace("password", "********")
                      .replace("secret", "[REDACTED]")
                      .transform(&MyPlugin::on_transform))
            .write(qcontrol::FileRwConfig{})           // Optional: write transform
            .set_path("/redirected/path")              // Optional: redirect the open
            .set_flags(O_RDONLY)                       // Optional: <fcntl.h>
            .set_mode(0644));                          // Optional: override create mode
}
```

**FileSession** is built by `FileSession::build()`.

| Method | Description |
|--------|-------------|
| `state(T)` | Move `T` into the session |
| `read(FileRwConfig)` | Read transform. The argument is an rvalue |
| `write(FileRwConfig)` | Write transform. The argument is an rvalue |
| `set_path(std::string_view)` | Redirect the open. An interior NUL throws `std::invalid_argument` |
| `set_flags(int)` | Replace the open flags. Unset is the host sentinel for "unchanged" |
| `set_mode(unsigned)` | Replace the create mode. Unset is `0`, which the host treats as unchanged |

**FileRwConfig** methods. Each takes `std::string_view` or `std::span<const std::byte>` where the value is bytes. The config owns those bytes.

| Method | Description |
|--------|-------------|
| `prefix` | Static prefix to prepend |
| `suffix` | Static suffix to append |
| `replace(needle, replacement)` | Add one pattern replacement |
| `patterns(std::span<const Pattern>)` | Add several patterns |
| `transform(member pointer)` | Custom transform member |

**Transform pipeline order:** `prefix` → `replace` → `transform` → `suffix`

A conditional prefix is a `transform` that calls `Buffer::prepend`. There is no separate prefix callback.

**Custom transform function:**

```cpp
qcontrol::FileAction on_transform(MyState& state, const qcontrol::FileContext& ctx, qcontrol::Buffer& buf) {
    // ctx provides: fd(), path(), path_utf8(), flags()
    // buf provides: the read and write methods below
    (void)state;
    if (buf.contains("sensitive")) {
        buf.replace_all("sensitive", "[HIDDEN]");
    }
    return qcontrol::pass;  // or qcontrol::block
}
```

Register it with `.transform(&MyPlugin::on_transform)` on the `FileRwConfig`. The state parameter is omitted when the file family has no state type.

**FileContext** — `fd()`, `path()`, `path_utf8()`, `flags()`. `path()` may be empty when the fd was not tracked from open.

### Buffer API

`BufferView` is read-only. `Buffer` adds the writes. Both are views of the host buffer and are valid only for the callback. String overloads take `std::string_view`. Byte overloads take `std::span<const std::byte>`.

**Read operations** (`BufferView` and `Buffer`):

| Method | Description |
|--------|-------------|
| `size()` | Buffer length |
| `empty()` | Whether the buffer is empty |
| `bytes()` | `std::span<const std::byte>` of the contents |
| `text()` | The same bytes as `std::string_view`. Invalid UTF-8 stays as-is |
| `text_utf8()` | `text()` when the bytes are UTF-8, otherwise empty |
| `contains` | Whether the buffer contains the needle |
| `starts_with` | Whether the buffer starts with the prefix |
| `ends_with` | Whether the buffer ends with the suffix |
| `find` | Byte offset of the needle, or empty when it is absent |

**Write operations** (`Buffer`):

| Method | Description |
|--------|-------------|
| `prepend` | Add data to the beginning |
| `append` | Add data to the end |
| `insert(pos, bytes)` | Insert at a byte offset. `pos == size()` appends. A larger position throws `std::out_of_range` |
| `replace` | Replace the first occurrence. Returns whether it changed the buffer |
| `replace_all` | Replace every occurrence. Returns the count |
| `remove` | Remove the first occurrence. Returns whether it changed the buffer |
| `remove_all` | Remove every occurrence. Returns the count |
| `remove_range(start, end)` | Remove a byte range. A range past `size()` throws `std::out_of_range` |
| `clear()` | Clear the contents |
| `assign` | Replace the entire contents |

### Patterns

```cpp
const qcontrol::Pattern patterns[] = {
    qcontrol::Pattern("password", "********"),
    qcontrol::Pattern("secret", "[REDACTED]"),
    qcontrol::Pattern("api_key", "[HIDDEN]"),
};

return qcontrol::FileOpenResult::session(
    qcontrol::FileSession::build().read(qcontrol::FileRwConfig{}.patterns(patterns)));
```

`Pattern` also accepts two `std::span<const std::byte>` arguments. The session keeps the needle and the replacement until close.

## Exec Operations

> **Note:** The explicit exec host exercises this ABI today. Agent-side transparent exec hooks are separate from the SDK surface.

### Callbacks

| Callback | Signature | Phase | Purpose |
|----------|-----------|-------|---------|
| `on_exec` | `ExecResult (const ExecEvent&)` | Before exec | Decide interception |
| `on_exec_stdin` | `ExecAction (State&, const StdinEvent&)` | Before stdin write | Observe or block |
| `on_exec_stdout` | `ExecAction (State&, const StdoutEvent&)` | After stdout read | Observe or block |
| `on_exec_stderr` | `ExecAction (State&, const StderrEvent&)` | After stderr read | Observe or block |
| `on_exec_exit` | `void (State&, const ExitEvent&)` | After exit | Cleanup state |

`State` is created by `on_exec`. Omit it when the exec family has no state.

### Events

**ExecEvent** — passed to `on_exec`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `path()` | `std::string_view` | Executable path |
| `path_utf8()` | `std::optional<std::string_view>` | `path()` when those bytes are UTF-8 |
| `argc()` | `std::size_t` | Argument count |
| `argv()` | `ExecStringList` | Arguments. A range of `std::string_view` |
| `envc()` | `std::size_t` | Environment variable count |
| `envp()` | `ExecStringList` | Environment entries (`KEY=VALUE`). A range of `std::string_view` |
| `cwd()` | `std::string_view` | Working directory. Empty when absent |
| `cwd_utf8()` | `std::optional<std::string_view>` | `cwd()` when those bytes are UTF-8 |

**StdinEvent** — passed to `on_exec_stdin`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `pid()` | `std::int32_t` | Child process ID |
| `count()` | `std::size_t` | Byte count |
| `data()` | `std::span<const std::byte>` | Bytes about to be written to stdin |

**StdoutEvent** / **StderrEvent**:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `pid()` | `std::int32_t` | Child process ID |
| `count()` | `std::size_t` | Requested byte count |
| `result()` | `ssize_t` | Bytes read or `-errno` |
| `data()` | `std::span<const std::byte>` | Bytes read. Empty when the read failed |

**ExitEvent** — passed to `on_exec_exit`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `pid()` | `std::int32_t` | Child process ID |
| `exit_code()` | `int` | Exit code when the process exited normally |
| `exit_signal()` | `int` | Signal number, or `0` when the process exited normally |
| `exited_normally()` | `bool` | Whether the process exited normally |

### Actions

**ExecResult** — return from `on_exec`:

| Spelling | Description |
|----------|-------------|
| `qcontrol::pass` | No interception |
| `qcontrol::block` | Block with EACCES |
| `qcontrol::block_errno(int)` | Block with a specific errno |
| `qcontrol::track(value)` | Track state only |
| `ExecResult::session(ExecSession)` | Intercept with a config |

**ExecAction** — return from stdin, stdout, stderr, and an exec transform: `pass`, `block`, `block_errno`.

### Sessions

```cpp
qcontrol::ExecResult on_exec(const qcontrol::ExecEvent&) {
    const std::string_view argv[] = {"wrapper", "--safe"};
    const std::string_view prepend[] = {"--verbose"};
    const std::string_view append[] = {"--", "extra"};
    const std::pair<std::string_view, std::string_view> env[] = {{"SAFE_MODE", "1"}};
    const std::string_view unset[] = {"DEBUG"};

    return qcontrol::ExecResult::session(
        qcontrol::ExecSession::build()
            .state(MyState{})
            .set_path("/usr/bin/safe-wrapper")
            .set_argv(argv)
            .prepend_argv(prepend)
            .append_argv(append)
            .set_env(env)
            .unset_env(unset)
            .set_cwd("/tmp/sandbox")
            .set_uid(1001)
            .set_gid(1001)
            .set_stdin(qcontrol::ExecRwConfig{}.replace("secret", "***"))
            .set_stdout(qcontrol::ExecRwConfig{}.prefix("[OUT] "))
            .set_stderr(qcontrol::ExecRwConfig{}.prefix("[ERR] ")));
}
```

The stream methods are `set_stdin`, `set_stdout`, and `set_stderr`. A translation unit that included `<cstdio>` can still call them: `stdin`, `stdout`, and `stderr` may be macros in that header.

**ExecSession** methods: `state(T)`, `set_path`, `set_argv`, `prepend_argv`, `append_argv`, `set_env` (a span of key/value pairs), `unset_env`, `set_cwd`, `set_uid(std::uint32_t)`, `set_gid(std::uint32_t)`, `set_stdin`, `set_stdout`, `set_stderr`. Any string stored into the session rejects an interior NUL with `std::invalid_argument`. The SDK owns those strings until `on_exec_exit`.

**ExecRwConfig** has the same shape as `FileRwConfig`: `prefix`, `suffix`, `replace`, `patterns`, `transform`. The transform member returns `ExecAction` and receives `ExecState&`, `const ExecContext&`, and `Buffer&`.

**ExecContext** — `pid()`, `path()`, `path_utf8()`, `argc()`, `argv()`.

## Network Operations

> **Note:** Proxy-backed `qcontrol run` already exercises this ABI today. Native agent-side network hooks are separate from the SDK surface.

### Callbacks

| Callback | Signature | Phase | Purpose |
|----------|-----------|-------|---------|
| `on_net_connect` | `ConnectResult (const ConnectEvent&)` | After connect() | Decide interception |
| `on_net_accept` | `AcceptResult (const AcceptEvent&)` | After accept() | Decide interception |
| `on_net_tls` | `NetPhaseAction (State&, const TlsEvent&)` | After TLS handshake | Observe or terminate |
| `on_net_domain` | `NetPhaseAction (State&, const DomainEvent&)` | Domain discovered | Observe or terminate |
| `on_net_protocol` | `NetPhaseAction (State&, const ProtocolEvent&)` | Protocol detected | Observe or terminate |
| `on_net_send` | `NetAction (State&, const SendEvent&)` | Before send | Observe or block |
| `on_net_recv` | `NetAction (State&, const RecvEvent&)` | After recv | Observe or block |
| `on_net_close` | `void (State&, const CloseEvent&)` | After close | Cleanup state |

Connect and accept each create state, and they share one net state type. Omit `State&` when the net family has no state.

### Events

Addresses are `std::string_view` of the host's presentation text. Ports are host-order `std::uint16_t`.

**ConnectEvent** — passed to `on_net_connect`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `fd()` | `int` | Socket file descriptor |
| `dst_addr()` | `std::string_view` | Destination address |
| `dst_port()` | `std::uint16_t` | Destination port |
| `src_addr()` | `std::string_view` | Local source address. Empty when not bound |
| `src_port()` | `std::uint16_t` | Local source port |
| `result()` | `int` | `0` on success, `-errno` on failure |
| `succeeded()` | `bool` | Whether connect succeeded |
| `process()` | `ProcessIdentity` | Originating process identity and ancestor executable lineage |

**AcceptEvent** — passed to `on_net_accept`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `fd()` | `int` | Accepted socket fd |
| `listen_fd()` | `int` | Listening socket fd |
| `src_addr()` | `std::string_view` | Remote client address |
| `src_port()` | `std::uint16_t` | Remote client port |
| `dst_addr()` | `std::string_view` | Local server address |
| `dst_port()` | `std::uint16_t` | Local server port |
| `result()` | `int` | fd on success, `-errno` on failure |
| `succeeded()` | `bool` | Whether accept succeeded |

**TlsEvent** — passed to `on_net_tls`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `fd()` | `int` | Socket fd |
| `version()` | `std::string_view` | TLS version (for example `TLSv1.3`) |
| `cipher()` | `std::string_view` | Cipher suite. Empty when absent |

**DomainEvent** — `fd()`, `domain()` (`std::string_view`).

**ProtocolEvent** — `fd()`, `protocol()` (`std::string_view`, for example `http/1.1` or `h2`).

**SendEvent** — `fd()`, `count()`, `data()` (`std::span<const std::byte>`). The bytes have not been sent.

**RecvEvent** — `fd()`, `count()`, `result()` (`ssize_t`), `data()`. `data()` is empty when the receive failed.

**CloseEvent** — `fd()`, `result()`, `succeeded()`. Success is `result == 0`.

### Actions

**ConnectResult** / **AcceptResult** — return from connect and accept:

| Spelling | Description |
|----------|-------------|
| `qcontrol::pass` | No interception |
| `qcontrol::block` | Block with EACCES |
| `qcontrol::block_errno(int)` | Block with a specific errno |
| `qcontrol::track(value)` | Track state only |
| `ConnectResult::session` / `AcceptResult::session` | Intercept with a `NetSession` |

**NetAction** — return from send, recv, and a net transform: `pass`, `block`, `block_errno`.

**NetPhaseAction** — return from `on_net_tls`, `on_net_domain`, and `on_net_protocol`:

| Spelling | Description |
|----------|-------------|
| `qcontrol::pass` | Keep the tracked connection open |
| `qcontrol::block` | Terminate the tracked connection |
| `qcontrol::block_errno(int)` | Terminate with a host-specific errno when the host supports it |

### Sessions

```cpp
qcontrol::ConnectResult on_net_connect(const qcontrol::ConnectEvent&) {
    return qcontrol::ConnectResult::session(
        qcontrol::NetSession::build()
            .state(MyState{})
            .set_addr("proxy.example.com")
            .set_port(8080)
            .inspection(qcontrol::InspectionMode::intercept)
            .send(qcontrol::NetRwConfig{}.replace("secret", "***"))
            .recv(qcontrol::NetRwConfig{}.prefix("[RECV] ")));
}
```

**NetSession** methods: `state(T)`, `set_addr(std::string_view)`, `set_port(std::uint16_t)`, `inspection(InspectionMode)`, `send(NetRwConfig)`, `recv(NetRwConfig)`. `set_addr` rejects an interior NUL.

`InspectionMode::keep` leaves the host default. `tunnel` prefers raw tunneling. `intercept` prefers active interception when the host can do it.

**NetRwConfig** matches `FileRwConfig`. Its transform returns `NetAction` and receives `NetState&`, `const NetContext&`, and `Buffer&`.

### Context

**NetContext**, passed to a transform and available from later HTTP and stream events:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `fd()` | `int` | Socket fd |
| `direction()` | `NetDirection` | `outbound` or `inbound` |
| `src_addr()` | `std::string_view` | Source address |
| `src_port()` | `std::uint16_t` | Source port |
| `dst_addr()` | `std::string_view` | Destination address |
| `dst_port()` | `std::uint16_t` | Destination port |
| `tls()` | `bool` | Whether TLS is active |
| `tls_version()` | `std::string_view` | TLS version. Empty when unknown |
| `tls_cipher()` | `std::string_view` | TLS cipher suite. Empty when unknown |
| `domain()` | `std::string_view` | Domain name. Empty when unknown |
| `protocol()` | `std::string_view` | Protocol. Empty when unknown |
| `process()` | `ProcessIdentity` | Originating process identity and ancestor executable lineage |

### Process

`ProcessIdentity` is returned from `ConnectEvent::process()` and `NetContext::process()`. A pid that does not fit in `std::int32_t` saturates.

| Method | Return Type | Description |
|--------|-------------|-------------|
| `pid()` | `std::int32_t` | Originating process ID |
| `exec_path()` | `std::string_view` | Originating executable path. Empty when absent |
| `lineage()` | `std::span<const ProcessLineageEntry>` | Ancestor executable lineage, nearest first |

**ProcessLineageEntry** — `pid()` (`std::int32_t`), `exec_path()` (`std::string_view`, empty when absent).

## HTTP Operations

> **Note:** Proxy-backed `qcontrol run` already exercises this ABI today. HTTP mutation is host-backed, so `head_mut()`, `headers_mut()`, and `body_mut()` are empty when the current host only supports observation.

### Callbacks

| Callback | Signature | Phase | Purpose |
|----------|-----------|-------|---------|
| `on_http_request` | `HttpRequestAction (HttpRequestEvent&)` | Request head | Observe, block, attach exchange state, choose request body scheduling |
| `on_http_request_body` | `HttpAction (State&, HttpBodyEvent&)` | Request body | Observe or edit the decoded request body |
| `on_http_request_trailers` | `HttpAction (State&, HttpTrailersEvent&)` | Request trailers | Observe or edit request trailers |
| `on_http_request_done` | `void (State&, const HttpMessageDoneEvent&)` | Request complete | Bookkeeping after the request finishes |
| `on_http_response` | `HttpAction (State&, HttpResponseEvent&)` | Response head | Observe, block, edit the response head, choose response body scheduling |
| `on_http_response_body` | `HttpAction (State&, HttpBodyEvent&)` | Response body | Observe or edit the decoded response body |
| `on_http_response_trailers` | `HttpAction (State&, HttpTrailersEvent&)` | Response trailers | Observe or edit response trailers |
| `on_http_response_done` | `void (State&, const HttpMessageDoneEvent&)` | Response complete | Bookkeeping after the response finishes |
| `on_http_exchange_close` | `void (State&, const HttpExchangeCloseEvent&)` | Exchange close | Final cleanup for tracked exchange state |

Only `on_http_request` may attach exchange state. Later HTTP callbacks still run when the plugin attached nothing, and the SDK then skips the member and returns pass. A callback that edits its event takes a non-const reference. The same callback may take `const Event&` when it does not edit. Done and close events are read-only.

### Actions and Body Scheduling

**HttpRequestAction** — returned from `on_http_request`:

| Spelling | Description |
|----------|-------------|
| `qcontrol::pass` | Continue normally |
| `qcontrol::block` | Reject the exchange |
| `qcontrol::track(value)` | Attach per-exchange state for later callbacks |
| `HttpRequestAction::pass().with_body_mode(mode)` | Pass and choose request body scheduling |
| `HttpRequestAction::track(value).with_body_mode(mode)` | Attach state and choose request body scheduling |

**HttpAction** — returned from body, trailer, and response callbacks: `pass`, `block`, and `HttpAction::pass().with_body_mode(mode)`. `with_body_mode` on `block` stays `block`.

| Mode | Meaning |
|------|---------|
| `BodyMode::keep` | Preserve the host's default body scheduling |
| `BodyMode::stream` | Deliver decoded body callbacks incrementally |
| `BodyMode::buffer` | Buffer the logical decoded body before the body callback runs |

`BodyMode::buffer` is the mode to request for a full-body rewrite. The request-head action schedules the request body. The response-head action schedules the response body.

### Events

**HttpRequestEvent** — passed to `on_http_request`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `ctx()` | `HttpContext` | Exchange metadata plus the underlying `NetContext` |
| `raw_target()` | `std::string_view` | Raw request-target |
| `raw_target_utf8()` | `std::optional<std::string_view>` | `raw_target()` when those bytes are UTF-8 |
| `method()` / `method_utf8()` | `std::string_view` / `std::optional<std::string_view>` | Normalized method |
| `scheme()` / `scheme_utf8()` | `std::optional<std::string_view>` | Normalized scheme. Empty when the host omitted it |
| `authority()` / `authority_utf8()` | `std::optional<std::string_view>` | Normalized authority. Empty when the host omitted it |
| `path()` / `path_utf8()` | `std::string_view` / `std::optional<std::string_view>` | Normalized path |
| `header_count()` | `std::size_t` | Request header count |
| `headers()` | `HeaderList` | Request headers as delivered |
| `original_headers()` | `HeaderList` | Headers from before plugin edits. Empty when the host kept no copy |
| `header(name)` | `std::optional<std::span<const std::byte>>` | First matching header value. Lookup is case-insensitive |
| `head()` | `std::optional<RequestHeadView>` | Read-only head. Empty when the host offered no head |
| `head_mut()` | `std::optional<RequestHead>` | Mutable head. Empty when the host offered no head |
| `headers_mut()` | `std::optional<HeaderEditor>` | Add, replace, or remove request headers |

**HttpResponseEvent** — passed to `on_http_response`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `ctx()` | `HttpContext` | Exchange metadata plus the underlying `NetContext` |
| `status_code()` | `std::uint16_t` | Response status code |
| `reason()` / `reason_utf8()` | `std::string_view` / `std::optional<std::string_view>` | Reason phrase |
| `header_count()` | `std::size_t` | Response header count |
| `headers()` | `HeaderList` | Response headers |
| `header(name)` | `std::optional<std::span<const std::byte>>` | First matching header value |
| `head()` / `head_mut()` | `std::optional<ResponseHeadView>` / `std::optional<ResponseHead>` | Read or rewrite status and reason |
| `headers_mut()` | `std::optional<HeaderEditor>` | Add, replace, or remove response headers |

**HttpBodyEvent** — passed to request and response body callbacks:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `ctx()` | `HttpContext` | Exchange metadata |
| `kind()` | `HttpMessageKind` | `request` or `response` |
| `bytes()` | `std::span<const std::byte>` | Decoded input bytes for this callback |
| `text_utf8()` | `std::optional<std::string_view>` | Those bytes when they are UTF-8 |
| `body()` | `std::optional<BufferView>` | Read-only output buffer. Empty when this chunk is not mutable |
| `body_mut()` | `std::optional<Buffer>` | Output buffer for inline edits. Empty when this chunk is not mutable |
| `offset()` | `std::uint64_t` | Decoded offset within the current message body |
| `flags()` | `HttpBodyFlags` | `transfer_decoded()`, `content_decoded()` |
| `end_of_stream()` | `bool` | Whether this callback carries the terminal body bytes |

The SDK does not parse or serialize JSON. Read `bytes()` and write `body_mut()`.

**HttpTrailersEvent** — `ctx()`, `kind()`, `header_count()`, `headers()`, `headers_mut()`. `headers_mut()` is empty when trailers are not mutable.

**HttpMessageDoneEvent** — `ctx()`, `kind()`, `body_bytes()` (`std::uint64_t`).

**HttpExchangeCloseEvent** — `ctx()`, `reason()` (`HttpCloseReason`: `complete`, `aborted`, `parse_error`, `connection_closed`, `upgraded`), `flags()` (`HttpExchangeFlags`: `request_done()`, `response_done()`).

**HttpContext** — `exchange_id()` (`std::uint64_t`), `stream_id()` (`std::optional<std::uint32_t>`, set for HTTP/2), `version()` (`HttpVersion`: `unknown`, `http10`, `http11`, `http2`), `net()` (`NetContext`).

### Mutable Helpers

**HeaderList** is a forward range of `HeaderView`. `HeaderView` has `name()`, `name_utf8()`, `value()`, and `value_utf8()`. Range-for and `(*it).name()` work. Dereference returns the view by value, so `it->name()` does not compile. `size()`, `empty()`, and `get(name)` inspect the block. `get` uses the host's case-insensitive HTTP lookup.

**HeaderEditor** — returned by `headers_mut()`:

| Method | Description |
|--------|-------------|
| `add(name, value)` | Append a header. Returns false when the host rejects the write |
| `set(name, value)` | Replace every value for that name. Returns false when the host rejects the write |
| `remove(name)` | Remove matching headers. Returns how many the host removed |

Overloads take `std::string_view` or `std::span<const std::byte>`. The editor is valid only while the event is mutable. Take it with `auto`, not `const auto`: the mutators are non-const.

**RequestHead** — returned by `head_mut()` on a request. Getters match the event. Setters return false when the host rejects the write: `set_method`, `set_scheme`, `set_authority`, `set_path`. `headers()` returns a `HeaderList`. `headers_mut()` returns a `HeaderEditor`.

**ResponseHead** — returned by `head_mut()` on a response: `status_code()`, `set_status_code(std::uint16_t)`, `reason()`, `reason_utf8()`, `set_reason`, `headers()`, `headers_mut()`.

### Inline Rewrite Example

```cpp
qcontrol::HttpRequestAction on_http_request(qcontrol::HttpRequestEvent& event) const {
    if (auto headers = event.headers_mut()) {
        headers->remove("proxy-connection");
        headers->set("x-qcontrol", "1");
    }
    return qcontrol::pass;
}

qcontrol::HttpAction on_http_response(State&, qcontrol::HttpResponseEvent& event) const {
    if (auto headers = event.headers_mut()) {
        headers->set("content-type", "text/plain; charset=utf-8");
    }
    return qcontrol::HttpAction::pass().with_body_mode(qcontrol::BodyMode::buffer);
}

qcontrol::HttpAction on_http_response_body(State&, qcontrol::HttpBodyEvent& event) const {
    if (event.end_of_stream()) {
        if (auto body = event.body_mut()) {
            body->assign("rewritten by qcontrol\n");
        }
    }
    return qcontrol::pass;
}
```

## SSE Operations

SSE stays inside one HTTP response. HTTP callbacks still own status, headers, and trailers, while qcontrol parses `text/event-stream` bodies into complete logical SSE events before your plugin sees them.

For `text/event-stream` responses, `on_http_response_body` still receives decoded body chunks. `on_sse_event` is an additional parsed view of those chunks. A plugin that implements both should keep exchange state and choose one semantic parser per exchange.

### Callbacks

| Callback | Signature | Phase | Purpose |
|----------|-----------|-------|---------|
| `on_sse_open` | `StreamAction (const SseOpenEvent&)` | After SSE response detection | Start one SSE stream and optionally attach stream-scoped state |
| `on_sse_event` | `StreamAction (State&, SseEvent&)` | Once per parsed event | Observe or rewrite one logical SSE event |
| `on_sse_close` | `void (State&, const SseCloseEvent&)` | When the stream ends | Observe the terminal close and clean up |

`on_sse_open` creates the first state object. A later SSE callback may replace it by returning `track`. Omit `State&` when the SSE family has no state.

### Events

Every SSE callback carries `StreamContext` through `ctx()`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `net()` | `NetContext` | Underlying normalized network context |
| `connection_id()` | `std::uint64_t` | Stable identifier for the owning tracked connection |
| `exchange_id()` | `std::uint64_t` | Stable identifier for the owning HTTP exchange |
| `http_version()` | `HttpVersion` | HTTP version that created this SSE stream |
| `protocol()` | `StreamProtocol` | `sse` for this family |

**SseOpenEvent** — `ctx()`, `content_type()` (`std::string_view`).

**SseEvent** — passed to `on_sse_event`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `ctx()` | `StreamContext` | Shared stream correlation context |
| `event_name()` / `event_name_utf8()` | `std::string_view` / `std::optional<std::string_view>` | Parsed `event:` field. Empty when absent |
| `id()` / `id_utf8()` | `std::string_view` / `std::optional<std::string_view>` | Parsed `id:` field. Empty when absent |
| `retry()` | `std::optional<std::uint64_t>` | Parsed `retry:` field. Empty when absent. Zero is a present retry |
| `data()` / `data_utf8()` | `std::string_view` / `std::optional<std::string_view>` | Parsed logical event data |
| `can_mutate()` | `bool` | Whether host-backed event mutation is available |

**SseCloseEvent** — `ctx()`, `reason()` (`HttpCloseReason`).

### Actions

| Spelling | Description |
|----------|-------------|
| `qcontrol::pass` | Continue forwarding the current SSE callback |
| `qcontrol::block` | Terminate the SSE response stream |
| `qcontrol::track(value)` | Attach or replace one SSE-stream-scoped object |

### Mutable Helpers

Setters return false when `can_mutate()` is false or the host rejects the write. They are non-const.

| Method | Description |
|--------|-------------|
| `set_event_name` / `clear_event_name` | Replace or remove the parsed `event:` field |
| `set_id` / `clear_id` | Replace or remove the parsed `id:` field |
| `set_retry(std::uint64_t)` / `clear_retry` | Replace or remove the parsed `retry:` field |
| `set_data` / `clear_data` | Replace or clear the logical event data |

String setters take `std::string_view` or `std::span<const std::byte>`.

### SSE Rewrite Example

```cpp
qcontrol::StreamAction on_sse_event(State&, qcontrol::SseEvent& event) const {
    const auto name = event.event_name_utf8();
    const auto data = event.data_utf8();
    if (event.can_mutate() && name == "heartbeat" && data == "ping") {
        event.set_data("pong");
    }
    return qcontrol::pass;
}
```

`event_name_utf8()` and `data_utf8()` are optionals. An empty optional compares unequal to a string. When a value is present, the comparison uses that view.

## WebSocket Operations

WebSocket is HTTP only through the upgrade handshake. HTTP callbacks still own the upgrade request and the `101 Switching Protocols` response, and qcontrol delivers logical post-upgrade WebSocket messages after frame parsing, client unmasking, and message reassembly.

### Callbacks

| Callback | Signature | Phase | Purpose |
|----------|-----------|-------|---------|
| `on_websocket_open` | `StreamAction (const WebSocketOpenEvent&)` | After a successful upgrade | Start one upgraded stream and optionally attach stream-scoped state |
| `on_websocket_send` | `StreamAction (State&, WebSocketMessageEvent&)` | Once per client-to-server message | Observe or rewrite one logical outgoing message |
| `on_websocket_recv` | `StreamAction (State&, WebSocketMessageEvent&)` | Once per server-to-client message | Observe or rewrite one logical incoming message |
| `on_websocket_close` | `void (State&, const WebSocketCloseEvent&)` | When the upgraded stream ends | Observe the terminal close and clean up |

Open creates the first state object. A later WebSocket callback may replace it by returning `track`.

### Events

WebSocket callbacks carry the same `StreamContext` as SSE. `protocol()` is `StreamProtocol::websocket`.

**WebSocketOpenEvent** — `ctx()`, `subprotocol()` (`std::string_view`, empty when absent), `extensions()` (`std::string_view`, empty when absent).

**WebSocketMessageEvent** — passed to `on_websocket_send` and `on_websocket_recv`:

| Method | Return Type | Description |
|--------|-------------|-------------|
| `ctx()` | `StreamContext` | Shared stream correlation context |
| `kind()` | `WebSocketMessageKind` | `text` or `binary` |
| `bytes()` | `std::span<const std::byte>` | Logical message payload |
| `text_utf8()` | `std::optional<std::string_view>` | Text of a text message. Empty for binary and for text that is not UTF-8 |
| `can_mutate()` | `bool` | Whether the host offered a buffer this callback may replace |
| `body_mut()` | `std::optional<Buffer>` | That buffer. Empty when `can_mutate()` is false |
| `assign(std::string_view)` | `bool` | Replace the logical payload. False when the host offered no buffer |
| `assign(std::span<const std::byte>)` | `bool` | Same replacement for raw bytes |

**WebSocketCloseEvent** — `ctx()`, `direction()` (`StreamDirection`: `client_to_server`, `server_to_client`, or `unknown`), `code()` (`std::uint16_t`, or `0`), `reason()` (`std::string_view`), `clean()` (`bool`).

### Actions

| Spelling | Description |
|----------|-------------|
| `qcontrol::pass` | Continue forwarding the current WebSocket callback |
| `qcontrol::block` | Terminate the upgraded WebSocket stream |
| `qcontrol::track(value)` | Attach or replace one upgraded-stream-scoped object |

qcontrol handles client masking and negotiated `permessage-deflate` before plugin callbacks, so plugins work with logical payload bytes rather than raw frames or compressed wire payloads.

### WebSocket Rewrite Example

```cpp
qcontrol::StreamAction on_websocket_send(State&, qcontrol::WebSocketMessageEvent& event) const {
    if (event.kind() == qcontrol::WebSocketMessageKind::text && event.can_mutate() &&
        event.text_utf8() == "hello") {
        event.assign("goodbye");
    }
    return qcontrol::pass;
}
```

## Netstat

`on_netstat` receives one batch. The callback cannot block or attach state. The records are valid only for the call. Decoding a record does not throw. A record this SDK does not understand becomes `NetstatEventKind`'s unrecognized alternative.

```cpp
void on_netstat(const qcontrol::NetstatEvents& events) const {
    for (const qcontrol::NetstatEvent& event : events) {
        // event.pid, event.at_ns, and event.kind
        // event.kind is a std::variant of the host event types
        (void)event;
    }
}
```

`NetstatEvents` is a random-access range. `size()` and `operator[]` are available. [netstat-observe](examples/netstat-observe/) counts each kind in the batch.

## Configuration

Operators configure a plugin through the `config:` value on its behavior entry. Plugin-specific settings belong there, not in environment variables, and a plugin never sets process environment. Reference secrets by file path; never put a secret in config.

### Delivery

`on_init` receives the initial effective config once, on the loading thread, before the plugin is published. `on_config` receives later updates only, never the initial config, and only for a plugin that initialized successfully. Both take `std::string_view`. Leave `on_config` unregistered to accept no updates.

The host calls `on_config` when the configuration a running session started from is edited: each plugin gets its complete new effective config, or `null` once its entry is removed. Calls for one plugin never overlap, unchanged config is skipped, and only the newest pending update is delivered.

Read the view's `size()` bytes. NUL termination is not guaranteed. The view is valid only during the call, so copy anything you keep. The contents are UTF-8 JSON and always either `null` (no config) or a JSON object: the host rejects any other shape before loading, so a plugin does not check the shape itself. A plugin without `on_init` accepts only `null`. Absent config is the four characters `null`, not an empty view.

### Schema

The SDK does not parse JSON and does not depend on a JSON library. Parse the view with a library the plugin chooses. Give every field a default, and reject any key the plugin does not define, so a misspelled field is rejected instead of ignored. `null` selects the defaults. A plugin that needs `on_init` for setup but takes no settings accepts only `null` and an empty object.

### Lifecycle

Return `qcontrol::ok` to accept. Throw `qcontrol::invalid_config` to reject the settings. Any other exception is a failure. Use one parse-and-validate function for both callbacks, and build everything a config needs before it takes effect:

1. Parse and validate the complete document.
2. Open or start anything the new settings require.
3. Publish the new settings; release what the previous settings held.

A rejected update therefore changes nothing. A failing `on_init` owns its own unwind: the host does not call `on_cleanup`. The SDK still destroys the plugin instance, so member destructors run.

```cpp
#include <qcontrol/plugin.hpp>

// This plugin takes no settings: only `null` and an empty object are accepted.
qcontrol::Status resolve(std::string_view config) {
    if (config == "null" || config == "{}") {
        return qcontrol::ok;
    }
    throw qcontrol::invalid_config("config takes no fields");
}

struct Configured {
    qcontrol::Status on_init(std::string_view config) {
        qcontrol::Status status = resolve(config);
        // Start resources and publish settings only after resolve returns.
        return status;
    }

    qcontrol::Status on_config(std::string_view config) {
        // Prepare replacements, publish, then release the old ones.
        return resolve(config);
    }
};
```

### Applying settings

By default each callback uses the settings in effect when it runs, so an accepted update applies from the next event. Pin settings to an operation instead only when one decision spans several callbacks (for example an HTTP request and its response), or when resources built from the settings must stay alive until the operation ends.

### Errors

`qcontrol::invalid_config` becomes C status `QCONTROL_CONFIG_INVALID` (1). Its message is copied into the host error buffer. Any other exception becomes status 2, and `exception::what()` is copied into the buffer. The SDK writes at most `error_cap - 1` bytes and a trailing NUL. A null buffer or a cap of 0 still returns the status and writes nothing.

Authors return `qcontrol::ok` from init and config. They do not construct the other `Status` enumerators. Those exist so the trampoline can map a throw onto the C status codes.

A reason names the field and the problem, never the value: config may hold paths or other sensitive text. An operational callback that throws does not use this path. It becomes the pass action for that callback.

### Testing

Unit-test updates by calling the exported callbacks directly. Cover accepted settings, each rejection, and that a rejected update leaves the previous settings in effect. An end-to-end check edits the session's configuration while the plugin runs; the host delivers the change through `on_config`.

## Building Plugins

### Include Path

Add `sdk/cpp/include` to the include path:

```text
-I /path/to/sdk/cpp/include
```

Do not point the compiler at `sdk/c`. The public C headers already live in `sdk/cpp/include`. The package does not require CMake, pkg-config, or an install prefix. There is no SDK library to link.

The examples in this directory are built with CMake. That file is one way to compile a plugin, not a requirement. Plugin authors do not need `CMakeLists.txt`.

### Project Setup

A plugin is one or more C++20 translation units that include the headers and export `qcontrol_plugin` once:

```text
my-plugin/
  hello.cpp
```

**hello.cpp:**

```cpp
#include <qcontrol/plugin.hpp>

struct MyPlugin {
    qcontrol::Status on_init(std::string_view) { return qcontrol::ok; }

    void on_cleanup() {}

    qcontrol::FileOpenResult on_file_open(const qcontrol::FileOpenEvent&) const {
        return qcontrol::pass;
    }
};

QCONTROL_EXPORT(qcontrol::plugin<MyPlugin>("my-plugin")
                    .on_init(&MyPlugin::on_init)
                    .on_cleanup(&MyPlugin::on_cleanup)
                    .on_file_open(&MyPlugin::on_file_open));
```

All callbacks are optional. Only implement and register what you need. Registering a callback the plugin never intends to handle changes host behavior. One shared library exports one `qcontrol_plugin`.

Each callback in this document has a builder method of the same name: `on_init`, `on_config`, `on_cleanup`, `on_file_open`, `on_file_read`, `on_file_write`, `on_file_close`, `on_file_op`, `on_exec`, `on_exec_stdin`, `on_exec_stdout`, `on_exec_stderr`, `on_exec_exit`, `on_net_connect`, `on_net_accept`, `on_net_tls`, `on_net_domain`, `on_net_protocol`, `on_net_send`, `on_net_recv`, `on_net_close`, `on_http_request`, `on_http_request_body`, `on_http_request_trailers`, `on_http_request_done`, `on_http_response`, `on_http_response_body`, `on_http_response_trailers`, `on_http_response_done`, `on_http_exchange_close`, `on_sse_open`, `on_sse_event`, `on_sse_close`, `on_websocket_open`, `on_websocket_send`, `on_websocket_recv`, `on_websocket_close`, and `on_netstat`. Calling the same `on_*` twice does not compile.

The ABI version remains `1`. Rebuild plugins against the current headers. The version does not detect an incompatible binary built against older headers.

### Building

C++20. The host loads a shared library and looks up `qcontrol_plugin`. On Windows, `QCONTROL_EXPORT` puts that symbol in the DLL export table when the translation unit is compiled into the shared library.

```bash
# Linux and other ELF hosts
c++ -std=c++20 -shared -fPIC -o libmy_plugin.so my_plugin.cpp \
    -I /path/to/sdk/cpp/include

# macOS
c++ -std=c++20 -shared -fPIC -o libmy_plugin.dylib my_plugin.cpp \
    -I /path/to/sdk/cpp/include

# Windows, MinGW. The C++ runtime is linked into the DLL. The process that
# loads the plugin does not have the toolchain bin directory on PATH.
c++ -std=c++20 -shared -static-libgcc -static-libstdc++ -o my_plugin.dll my_plugin.cpp \
    -I /path/to/sdk/cpp/include -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic
```

Do not add `sdk/c` to the include path.

CMake is optional. A plugin that already uses it can add the include directory to a shared library target:

```cmake
cmake_minimum_required(VERSION 3.16)
project(my_plugin LANGUAGES CXX)
add_library(my_plugin SHARED my_plugin.cpp)
target_compile_features(my_plugin PRIVATE cxx_std_20)
target_include_directories(my_plugin PRIVATE /path/to/sdk/cpp/include)
if(MINGW)
    target_link_options(my_plugin PRIVATE -static-libgcc -static-libstdc++)
    target_link_libraries(my_plugin PRIVATE "-Wl,-Bstatic" "-lwinpthread" "-Wl,-Bdynamic")
endif()
```

`sdk/cpp/CMakeLists.txt` builds the examples and the SDK tests. It does not build a library a plugin is expected to link.

### Windows

`run.cmd` starts a program inside the MSYS2 or Cygwin environment installed by `scripts/setup-windows-env.ps1`. With no arguments it runs `make`. A leading `cmake` or `ctest` runs that tool instead.

```text
.\run
.\run cmake --version
```

The setup scripts (`scripts/setup-linux-env.sh`, `scripts/setup-mac-env.sh`, `scripts/setup-windows-env.ps1`) install only what this SDK needs to configure, build, test, and run the example harnesses. They do not install the qcontrol Rust, Zig, or Frida toolchain. MSVC is not the Windows compiler for this SDK. The public C headers include `<sys/types.h>`, which MinGW provides.

### Plugin Lifecycle

```cpp
qcontrol::Status on_init(std::string_view config) {
    // Called once with the initial config, before the plugin is published.
    (void)config;
    return qcontrol::ok;
}

qcontrol::Status on_config(std::string_view config) {
    // Later updates only. See Configuration.
    (void)config;
    return qcontrol::ok;
}

void on_cleanup() {
    // Called before the plugin is unloaded, after a successful init.
}
```

The host may call operational callbacks on many threads at once. The SDK adds no lock around the plugin object or around session state. Shared mutable data on the plugin is the plugin's to synchronize.

### Logger Utility

Thread-safe file logger. A write from a file callback must not re-enter the plugin through the log write, so a nested write on the same thread returns without appending.

`plugin.hpp` does not include the logger. Include it yourself:

```cpp
#include <qcontrol/log.hpp>
#include <qcontrol/plugin.hpp>

qcontrol::Logger& logger() {
    static qcontrol::Logger log;
    return log;
}

qcontrol::Status on_init(std::string_view) {
    logger().open();  // QCONTROL_LOG_FILE, or /tmp/qcontrol.log
    logger().write("[my-plugin] started\n");
    return qcontrol::ok;
}

void on_cleanup() {
    logger().write("[my-plugin] stopped\n");
    logger().close();
}

qcontrol::FileOpenResult on_file_open(const qcontrol::FileOpenEvent& event) const {
    logger().write(std::string("open: ") + std::string(event.path()));
    return qcontrol::pass;
}
```

`open()` may be called more than once. The first successful open wins. `write` before a successful open does nothing. `open(const std::filesystem::path&)` opens a chosen path under that same rule. `close()` is safe to call more than once, and the destructor calls it. The examples call `logger().open()` from `on_init`.

The log file path is controlled by `QCONTROL_LOG_FILE` (default: `/tmp/qcontrol.log`).

## Running Plugins

List built shared libraries by `name` and `path` under a behavior's `plugins` in `config.yaml`, then select the behavior with `qcontrol run --behavior`:

```yaml
behaviors:
  my-plugins:
    plugins:
      - name: my-plugin
        path: /absolute/path/to/libmy_plugin.so
```

```bash
qcontrol run --behavior my-plugins -- ./target
```

On Windows the path is the `.dll` produced by the MinGW link above.

The lower-level hosts also honor `QCONTROL_PLUGINS` for comma-separated plugin library paths:

```bash
QCONTROL_PLUGINS=./logger.so,./blocker.so qcontrol run -- ./target
```

## Environment Variables

| Variable | Default | Description |
|----------|---------|-------------|
| `QCONTROL_PLUGINS` | (none) | Comma-separated paths to plugin shared libraries |
| `QCONTROL_LOG_FILE` | `/tmp/qcontrol.log` | Log file path for the `Logger` utility |

## License

Apache License 2.0

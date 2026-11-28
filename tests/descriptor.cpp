/**
 * @file tests/descriptor.cpp
 * @brief Registration and export checks for one `qcontrol_plugin` descriptor.
 *
 * These cases call the C function pointers the builder installs. They do
 * not load a plugin into the qcontrol process. One translation unit can
 * export one `qcontrol_plugin` symbol, so the other plugins in this file
 * are inspected through `descriptor()`.
 */

#include <qcontrol/plugin.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

/**
 * Every callback slot, in the order the C descriptor declares them.
 * A slot the builder forgets shows up as a null in the full-list test
 * or a non-null in the empty test.
 */
std::vector<const void*> callback_slots(const qcontrol_plugin_t& desc) {
    return {
        reinterpret_cast<const void*>(desc.on_init),
        reinterpret_cast<const void*>(desc.on_cleanup),
        reinterpret_cast<const void*>(desc.on_file_open),
        reinterpret_cast<const void*>(desc.on_file_read),
        reinterpret_cast<const void*>(desc.on_file_write),
        reinterpret_cast<const void*>(desc.on_file_close),
        reinterpret_cast<const void*>(desc.on_file_op),
        reinterpret_cast<const void*>(desc.on_exec),
        reinterpret_cast<const void*>(desc.on_exec_stdin),
        reinterpret_cast<const void*>(desc.on_exec_stdout),
        reinterpret_cast<const void*>(desc.on_exec_stderr),
        reinterpret_cast<const void*>(desc.on_exec_exit),
        reinterpret_cast<const void*>(desc.on_net_connect),
        reinterpret_cast<const void*>(desc.on_net_accept),
        reinterpret_cast<const void*>(desc.on_net_tls),
        reinterpret_cast<const void*>(desc.on_net_domain),
        reinterpret_cast<const void*>(desc.on_net_protocol),
        reinterpret_cast<const void*>(desc.on_net_send),
        reinterpret_cast<const void*>(desc.on_net_recv),
        reinterpret_cast<const void*>(desc.on_net_close),
        reinterpret_cast<const void*>(desc.on_http_request),
        reinterpret_cast<const void*>(desc.on_http_request_body),
        reinterpret_cast<const void*>(desc.on_http_request_trailers),
        reinterpret_cast<const void*>(desc.on_http_request_done),
        reinterpret_cast<const void*>(desc.on_http_response),
        reinterpret_cast<const void*>(desc.on_http_response_body),
        reinterpret_cast<const void*>(desc.on_http_response_trailers),
        reinterpret_cast<const void*>(desc.on_http_response_done),
        reinterpret_cast<const void*>(desc.on_http_exchange_close),
        reinterpret_cast<const void*>(desc.on_websocket_open),
        reinterpret_cast<const void*>(desc.on_websocket_send),
        reinterpret_cast<const void*>(desc.on_websocket_recv),
        reinterpret_cast<const void*>(desc.on_websocket_close),
        reinterpret_cast<const void*>(desc.on_sse_open),
        reinterpret_cast<const void*>(desc.on_sse_event),
        reinterpret_cast<const void*>(desc.on_sse_close),
        reinterpret_cast<const void*>(desc.on_netstat),
        reinterpret_cast<const void*>(desc.on_config),
    };
}

struct Empty {};

struct OneExport {
    qcontrol::Status init(std::string_view) const { return qcontrol::ok; }
};

struct Twice {
    qcontrol::Status init(std::string_view);
};

struct WrongSignature {
    int init(int);
};

struct FileStateA {};
struct FileStateB {};

struct TwoStateTypes {
    qcontrol::FileAction read(FileStateA&, const qcontrol::FileReadEvent&);
    qcontrol::FileAction write(FileStateB&, const qcontrol::FileWriteEvent&);
};

struct StatelessThenStateful {
    qcontrol::FileAction read(const qcontrol::FileReadEvent&);
    qcontrol::FileAction write(FileStateA&, const qcontrol::FileWriteEvent&);
};

struct StatefulThenStateless {
    qcontrol::FileAction read(FileStateA&, const qcontrol::FileReadEvent&);
    qcontrol::FileAction write(const qcontrol::FileWriteEvent&);
};

/**
 * True when the expression is well-formed after substituting `T`.
 * The check has to live in a template. A failed constraint outside a
 * template is a hard error rather than a false requirement.
 */
template <class T>
constexpr bool registers_init_twice() {
    return requires { qcontrol::plugin<T>("twice").on_init(&T::init).on_init(&T::init); };
}

template <class T>
constexpr bool registers_wrong_init() {
    return requires { qcontrol::plugin<T>("wrong").on_init(&T::init); };
}

template <class T>
constexpr bool mixes_two_state_types() {
    return requires {
        qcontrol::plugin<T>("mix").on_file_read(&T::read).on_file_write(&T::write);
    };
}

template <class T>
constexpr bool can_construct_status_from_int() {
    return requires { T{2}; };
}

template <class T>
constexpr bool has_failed_status() {
    return requires { T::failed; };
}

struct ConstAndMutable {
    static const ConstAndMutable* from_init;
    static ConstAndMutable* from_config;
    static int constructed;

    ConstAndMutable() { ++constructed; }

    qcontrol::Status init(std::string_view) const {
        from_init = this;
        return qcontrol::ok;
    }

    qcontrol::Status config(std::string_view) {
        from_config = this;
        return qcontrol::ok;
    }
};

const ConstAndMutable* ConstAndMutable::from_init = nullptr;
ConstAndMutable* ConstAndMutable::from_config = nullptr;
int ConstAndMutable::constructed = 0;

struct Overlap {
    static std::atomic<int> inside;
    static std::atomic<int> peak;
    static std::atomic<bool> wait_for_peer;

    qcontrol::FileOpAction op(const qcontrol::FileOpEvent&) {
        if (!wait_for_peer.load(std::memory_order_relaxed)) {
            return qcontrol::pass;
        }
        // Both threads have to be inside this member together. A lock
        // around the plugin object would keep `peak` at one.
        const int now = inside.fetch_add(1, std::memory_order_acq_rel) + 1;
        int seen = peak.load(std::memory_order_relaxed);
        while (now > seen && !peak.compare_exchange_weak(seen, now, std::memory_order_relaxed)) {
        }
        const auto start = std::chrono::steady_clock::now();
        while (inside.load(std::memory_order_acquire) < 2) {
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(2)) {
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        inside.fetch_sub(1, std::memory_order_acq_rel);
        return qcontrol::pass;
    }
};

std::atomic<int> Overlap::inside{0};
std::atomic<int> Overlap::peak{0};
std::atomic<bool> Overlap::wait_for_peer{false};

/**
 * One stateless member for every descriptor slot.
 * The chain below is the compile check that the builder accepts the
 * full callback list. The test then checks that none of the C slots
 * stayed null.
 */
struct AllStateless {
    qcontrol::Status init(std::string_view) const { return qcontrol::ok; }
    void cleanup() const {}
    qcontrol::Status config(std::string_view) const { return qcontrol::ok; }

    qcontrol::FileOpenResult file_open(const qcontrol::FileOpenEvent&) const { return qcontrol::pass; }
    qcontrol::FileAction file_read(const qcontrol::FileReadEvent&) const { return qcontrol::pass; }
    qcontrol::FileAction file_write(const qcontrol::FileWriteEvent&) const { return qcontrol::pass; }
    void file_close(const qcontrol::FileCloseEvent&) const {}
    qcontrol::FileOpAction file_op(const qcontrol::FileOpEvent&) const { return qcontrol::pass; }

    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) const { return qcontrol::pass; }
    qcontrol::ExecAction exec_stdin(const qcontrol::StdinEvent&) const { return qcontrol::pass; }
    qcontrol::ExecAction exec_stdout(const qcontrol::StdoutEvent&) const { return qcontrol::pass; }
    qcontrol::ExecAction exec_stderr(const qcontrol::StderrEvent&) const { return qcontrol::pass; }
    void exec_exit(const qcontrol::ExitEvent&) const {}

    qcontrol::ConnectResult net_connect(const qcontrol::ConnectEvent&) const { return qcontrol::pass; }
    qcontrol::AcceptResult net_accept(const qcontrol::AcceptEvent&) const { return qcontrol::pass; }
    qcontrol::NetPhaseAction net_tls(const qcontrol::TlsEvent&) const { return qcontrol::pass; }
    qcontrol::NetPhaseAction net_domain(const qcontrol::DomainEvent&) const { return qcontrol::pass; }
    qcontrol::NetPhaseAction net_protocol(const qcontrol::ProtocolEvent&) const { return qcontrol::pass; }
    qcontrol::NetAction net_send(const qcontrol::SendEvent&) const { return qcontrol::pass; }
    qcontrol::NetAction net_recv(const qcontrol::RecvEvent&) const { return qcontrol::pass; }
    void net_close(const qcontrol::CloseEvent&) const {}

    qcontrol::HttpRequestAction http_request(const qcontrol::HttpRequestEvent&) const {
        return qcontrol::pass;
    }
    qcontrol::HttpAction http_request_body(const qcontrol::HttpBodyEvent&) const { return qcontrol::pass; }
    qcontrol::HttpAction http_request_trailers(const qcontrol::HttpTrailersEvent&) const {
        return qcontrol::pass;
    }
    void http_request_done(const qcontrol::HttpMessageDoneEvent&) const {}
    qcontrol::HttpAction http_response(const qcontrol::HttpResponseEvent&) const { return qcontrol::pass; }
    qcontrol::HttpAction http_response_body(const qcontrol::HttpBodyEvent&) const { return qcontrol::pass; }
    qcontrol::HttpAction http_response_trailers(const qcontrol::HttpTrailersEvent&) const {
        return qcontrol::pass;
    }
    void http_response_done(const qcontrol::HttpMessageDoneEvent&) const {}
    void http_exchange_close(const qcontrol::HttpExchangeCloseEvent&) const {}

    qcontrol::StreamAction ws_open(const qcontrol::WebSocketOpenEvent&) const { return qcontrol::pass; }
    qcontrol::StreamAction ws_send(const qcontrol::WebSocketMessageEvent&) const { return qcontrol::pass; }
    qcontrol::StreamAction ws_recv(const qcontrol::WebSocketMessageEvent&) const { return qcontrol::pass; }
    void ws_close(const qcontrol::WebSocketCloseEvent&) const {}

    qcontrol::StreamAction sse_open(const qcontrol::SseOpenEvent&) const { return qcontrol::pass; }
    qcontrol::StreamAction sse_event(const qcontrol::SseEvent&) const { return qcontrol::pass; }
    void sse_close(const qcontrol::SseCloseEvent&) const {}

    void netstat(const qcontrol::NetstatEvents&) const {}
};

qcontrol_plugin_t all_descriptor() {
    return qcontrol::plugin<AllStateless>("all")
        .on_init(&AllStateless::init)
        .on_cleanup(&AllStateless::cleanup)
        .on_file_open(&AllStateless::file_open)
        .on_file_read(&AllStateless::file_read)
        .on_file_write(&AllStateless::file_write)
        .on_file_close(&AllStateless::file_close)
        .on_file_op(&AllStateless::file_op)
        .on_exec(&AllStateless::exec)
        .on_exec_stdin(&AllStateless::exec_stdin)
        .on_exec_stdout(&AllStateless::exec_stdout)
        .on_exec_stderr(&AllStateless::exec_stderr)
        .on_exec_exit(&AllStateless::exec_exit)
        .on_net_connect(&AllStateless::net_connect)
        .on_net_accept(&AllStateless::net_accept)
        .on_net_tls(&AllStateless::net_tls)
        .on_net_domain(&AllStateless::net_domain)
        .on_net_protocol(&AllStateless::net_protocol)
        .on_net_send(&AllStateless::net_send)
        .on_net_recv(&AllStateless::net_recv)
        .on_net_close(&AllStateless::net_close)
        .on_http_request(&AllStateless::http_request)
        .on_http_request_body(&AllStateless::http_request_body)
        .on_http_request_trailers(&AllStateless::http_request_trailers)
        .on_http_request_done(&AllStateless::http_request_done)
        .on_http_response(&AllStateless::http_response)
        .on_http_response_body(&AllStateless::http_response_body)
        .on_http_response_trailers(&AllStateless::http_response_trailers)
        .on_http_response_done(&AllStateless::http_response_done)
        .on_http_exchange_close(&AllStateless::http_exchange_close)
        .on_websocket_open(&AllStateless::ws_open)
        .on_websocket_send(&AllStateless::ws_send)
        .on_websocket_recv(&AllStateless::ws_recv)
        .on_websocket_close(&AllStateless::ws_close)
        .on_sse_open(&AllStateless::sse_open)
        .on_sse_event(&AllStateless::sse_event)
        .on_sse_close(&AllStateless::sse_close)
        .on_netstat(&AllStateless::netstat)
        .on_config(&AllStateless::config)
        .descriptor();
}

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<OneExport>("one-export").on_init(&OneExport::init));

constexpr char kInteriorNul[] = {'a', '\0', 'b', '\0'};
constexpr char kCleanName[] = "plugin";
static_assert(!qcontrol::detail::name_ok(kInteriorNul));
static_assert(qcontrol::detail::name_ok(kCleanName));
static_assert(!registers_init_twice<Twice>());
static_assert(!registers_wrong_init<WrongSignature>());
static_assert(!mixes_two_state_types<TwoStateTypes>());
static_assert(!mixes_two_state_types<StatelessThenStateful>());
static_assert(!mixes_two_state_types<StatefulThenStateless>());
static_assert(!can_construct_status_from_int<qcontrol::Status>());
static_assert(!has_failed_status<qcontrol::Status>());
static_assert(qcontrol::ok.code() == QCONTROL_CONFIG_OK);
static_assert(qcontrol::Status::ok.code() == QCONTROL_CONFIG_OK);

/**
 * Mutable events accept a non-const reference. Read-only events do not.
 * The check lives in a template so a rejected signature is a false
 * requirement rather than a hard error.
 */
struct MutableBody {
    qcontrol::HttpAction body(int&, qcontrol::HttpBodyEvent&) const { return qcontrol::pass; }
};

struct NonConstOpen {
    qcontrol::FileOpenResult open(qcontrol::FileOpenEvent&);
};

struct NonConstDone {
    void done(qcontrol::HttpMessageDoneEvent&);
};

template <class T>
constexpr bool registers_mutable_body() {
    return requires { qcontrol::plugin<T>("mbody").on_http_request_body(&T::body); };
}

template <class T>
constexpr bool registers_nonconst_open() {
    return requires { qcontrol::plugin<T>("nopen").on_file_open(&T::open); };
}

template <class T>
constexpr bool registers_nonconst_done() {
    return requires { qcontrol::plugin<T>("ndone").on_http_request_done(&T::done); };
}

static_assert(registers_mutable_body<MutableBody>());
static_assert(!registers_nonconst_open<NonConstOpen>());
static_assert(!registers_nonconst_done<NonConstDone>());

struct MutableHttpRequest {
    static int calls;

    qcontrol::HttpRequestAction request(qcontrol::HttpRequestEvent&) {
        ++calls;
        return qcontrol::pass;
    }
};

int MutableHttpRequest::calls = 0;

TEST(Descriptor, EmptyPluginLeavesEverySlotNull) {
    constexpr auto built = qcontrol::plugin<Empty>("empty");
    const qcontrol_plugin_t desc = built.descriptor();
    EXPECT_EQ(desc.version, QCONTROL_PLUGIN_VERSION);
    EXPECT_STREQ(desc.name, "empty");
    const auto slots = callback_slots(desc);
    ASSERT_EQ(slots.size(), 38u);
    for (const void* slot : slots) {
        EXPECT_EQ(slot, nullptr);
    }
}

TEST(Descriptor, OneCallbackFillsOnlyThatSlot) {
    EXPECT_EQ(qcontrol_plugin.version, QCONTROL_PLUGIN_VERSION);
    EXPECT_STREQ(qcontrol_plugin.name, "one-export");
    EXPECT_NE(qcontrol_plugin.on_init, nullptr);

    auto slots = callback_slots(qcontrol_plugin);
    ASSERT_EQ(slots.size(), 38u);
    int filled = 0;
    for (const void* slot : slots) {
        if (slot != nullptr) {
            ++filled;
        }
    }
    EXPECT_EQ(filled, 1);

    qcontrol_string_view_t config{"{}", 2};
    char error[8] = {};
    EXPECT_EQ(qcontrol_plugin.on_init(&config, error, sizeof error), QCONTROL_CONFIG_OK);

#if defined(_WIN32)
    const auto* exported = reinterpret_cast<const qcontrol_plugin_t*>(
        GetProcAddress(GetModuleHandleA(nullptr), "qcontrol_plugin"));
    ASSERT_NE(exported, nullptr);
    EXPECT_EQ(exported, &qcontrol_plugin);
    EXPECT_EQ(exported->version, QCONTROL_PLUGIN_VERSION);
#else
    GTEST_SKIP() << "the PE export table is the Windows half of this check";
#endif
}

TEST(Descriptor, FullStatelessListFillsEverySlot) {
    const qcontrol_plugin_t desc = all_descriptor();
    EXPECT_EQ(desc.version, QCONTROL_PLUGIN_VERSION);
    EXPECT_STREQ(desc.name, "all");
    const auto slots = callback_slots(desc);
    ASSERT_EQ(slots.size(), 38u);
    for (const void* slot : slots) {
        EXPECT_NE(slot, nullptr);
    }

    EXPECT_EQ(desc.on_init(nullptr, nullptr, 0), QCONTROL_CONFIG_OK);
    const qcontrol_file_op_action_t op = desc.on_file_op(nullptr);
    EXPECT_EQ(op.type, QCONTROL_FILE_OP_ACTION_PASS);
    desc.on_netstat(nullptr, 0);
}

TEST(Descriptor, ConstAndNonConstMembersShareOneObject) {
    ConstAndMutable::from_init = nullptr;
    ConstAndMutable::from_config = nullptr;
    ConstAndMutable::constructed = 0;

    const auto desc = qcontrol::plugin<ConstAndMutable>("both")
                          .on_init(&ConstAndMutable::init)
                          .on_config(&ConstAndMutable::config)
                          .descriptor();
    ASSERT_NE(desc.on_init, nullptr);
    ASSERT_NE(desc.on_config, nullptr);

    EXPECT_EQ(desc.on_init(nullptr, nullptr, 0), QCONTROL_CONFIG_OK);
    EXPECT_EQ(ConstAndMutable::constructed, 1);
    EXPECT_EQ(desc.on_config(nullptr, nullptr, 0), QCONTROL_CONFIG_OK);
    EXPECT_EQ(ConstAndMutable::constructed, 1);
    ASSERT_NE(ConstAndMutable::from_init, nullptr);
    ASSERT_NE(ConstAndMutable::from_config, nullptr);
    EXPECT_EQ(static_cast<const void*>(ConstAndMutable::from_init),
              static_cast<const void*>(ConstAndMutable::from_config));
}

TEST(Descriptor, OperationalCallbacksAreNotSerialized) {
    const auto desc =
        qcontrol::plugin<Overlap>("overlap").on_file_op(&Overlap::op).descriptor();
    ASSERT_NE(desc.on_file_op, nullptr);

    // Construct the one plugin object before the overlap window.
    // `call_once` may serialize that first construction. It must not
    // serialize the callbacks that follow.
    Overlap::wait_for_peer.store(false, std::memory_order_relaxed);
    desc.on_file_op(nullptr);

    Overlap::inside.store(0, std::memory_order_relaxed);
    Overlap::peak.store(0, std::memory_order_relaxed);
    Overlap::wait_for_peer.store(true, std::memory_order_release);

    std::thread first([&desc] { desc.on_file_op(nullptr); });
    std::thread second([&desc] { desc.on_file_op(nullptr); });
    first.join();
    second.join();

    EXPECT_EQ(Overlap::peak.load(std::memory_order_relaxed), 2);
}

TEST(Descriptor, InvalidConfigIsARuntimeError) {
    const qcontrol::invalid_config rejected("field missing");
    EXPECT_TRUE((std::is_base_of_v<std::runtime_error, qcontrol::invalid_config>));
    EXPECT_STREQ(rejected.what(), "field missing");
}

TEST(Descriptor, MutableHttpRequestRegistersAndRuns) {
    MutableHttpRequest::calls = 0;
    const auto http = qcontrol::plugin<MutableHttpRequest>("mutable-http")
                          .on_http_request(&MutableHttpRequest::request)
                          .descriptor();
    ASSERT_NE(http.on_http_request, nullptr);

    qcontrol_http_request_event_t requested{};
    const qcontrol_http_action_t action = http.on_http_request(&requested);
    EXPECT_EQ(action.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(MutableHttpRequest::calls, 1);

    // Building the descriptor instantiates the stateful mutable trampoline.
    // A null session skips the member and still returns pass.
    const auto body =
        qcontrol::plugin<MutableBody>("mutable-body").on_http_request_body(&MutableBody::body).descriptor();
    ASSERT_NE(body.on_http_request_body, nullptr);
    qcontrol_http_body_event_t chunk{};
    const qcontrol_http_action_t skipped = body.on_http_request_body(nullptr, &chunk);
    EXPECT_EQ(skipped.type, QCONTROL_HTTP_ACTION_PASS);
}

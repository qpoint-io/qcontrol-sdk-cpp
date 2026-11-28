/**
 * @file tests/session.cpp
 * @brief File session identity and teardown through the C callbacks.
 *
 * The tests register a plugin, call the C function pointers, and check the
 * user object the host would pass back. File, exec, net, HTTP, WebSocket,
 * and SSE sessions are covered. They do not load the plugin into qcontrol.
 */

#include <qcontrol/plugin.hpp>

#include <gtest/gtest.h>

#include <cerrno>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

/**
 * User object whose destructor records itself.
 * Move-constructed objects are the ones the session owns. The temporary that
 * was moved from does not count, so a factory's by-value parameter stays quiet.
 */
struct Box {
    static int alive;
    static std::vector<int> log;
    static Box* live;

    int id = 0;
    bool owned = false;

    explicit Box(int id) : id(id) {}

    Box(const Box&) = delete;

    Box(Box&& other) noexcept : id(other.id), owned(true) {
        ++alive;
        live = this;
    }

    ~Box() {
        if (!owned) {
            return;
        }
        --alive;
        log.push_back(9);
        if (live == this) {
            live = nullptr;
        }
    }
};

int Box::alive = 0;
std::vector<int> Box::log;
Box* Box::live = nullptr;

void observe(int step) noexcept { Box::log.push_back(step); }

struct Observe {
    explicit Observe(void (*fn)(int) noexcept) { qcontrol::detail::file_release_observer = fn; }
    ~Observe() { qcontrol::detail::file_release_observer = nullptr; }
};

struct TrackPlugin {
    static int next_id;
    static int reads;
    static Box* seen;

    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) { return qcontrol::track(Box{next_id++}); }

    qcontrol::FileAction read(Box& box, const qcontrol::FileReadEvent&) {
        ++reads;
        seen = &box;
        return qcontrol::pass;
    }

    void close(Box&, const qcontrol::FileCloseEvent&) { Box::log.push_back(0); }
};

int TrackPlugin::next_id = 1;
int TrackPlugin::reads = 0;
Box* TrackPlugin::seen = nullptr;

struct ThrowRead {
    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) { return qcontrol::track(Box{1}); }

    qcontrol::FileAction read(Box&, const qcontrol::FileReadEvent&) { throw std::runtime_error("read failed"); }

    void close(Box&, const qcontrol::FileCloseEvent&) { Box::log.push_back(0); }
};

struct ThrowClose {
    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) { return qcontrol::track(Box{1}); }

    void close(Box&, const qcontrol::FileCloseEvent&) {
        Box::log.push_back(0);
        throw std::runtime_error("close failed");
    }
};

struct OpenOnly {
    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) { return qcontrol::track(Box{4}); }
};

struct PassPlugin {
    static int reads;

    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) { return qcontrol::pass; }

    qcontrol::FileAction read(Box&, const qcontrol::FileReadEvent&) {
        ++reads;
        return qcontrol::pass;
    }
};

int PassPlugin::reads = 0;

struct SessionPlugin {
    static int next_id;
    static Box* seen;

    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) {
        return qcontrol::FileOpenResult::session(qcontrol::FileSession::build().state(Box{next_id++}));
    }

    qcontrol::FileAction read(Box& box, const qcontrol::FileReadEvent&) {
        seen = &box;
        return qcontrol::block;
    }

    void close(Box&, const qcontrol::FileCloseEvent&) { Box::log.push_back(0); }
};

int SessionPlugin::next_id = 1;
Box* SessionPlugin::seen = nullptr;

struct StateA;
struct StateB;

struct TwoStates {
    qcontrol::FileAction read(StateA&, const qcontrol::FileReadEvent&);
    qcontrol::FileAction write(StateB&, const qcontrol::FileWriteEvent&);
};

template <class T>
constexpr bool mixes_file_state() {
    return requires { qcontrol::plugin<T>("mix").on_file_read(&T::read).on_file_write(&T::write); };
}

struct ExecObserve {
    explicit ExecObserve(void (*fn)(int) noexcept) { qcontrol::detail::exec_release_observer = fn; }
    ~ExecObserve() { qcontrol::detail::exec_release_observer = nullptr; }
};

struct ExecTrack {
    static int next_id;
    static int reads;
    static Box* seen;

    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) { return qcontrol::track(Box{next_id++}); }

    qcontrol::ExecAction stdin_cb(Box& box, const qcontrol::StdinEvent&) {
        ++reads;
        seen = &box;
        return qcontrol::pass;
    }

    void exit_cb(Box&, const qcontrol::ExitEvent&) { Box::log.push_back(0); }
};

int ExecTrack::next_id = 1;
int ExecTrack::reads = 0;
Box* ExecTrack::seen = nullptr;

struct ExecThrowStdin {
    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) { return qcontrol::track(Box{1}); }

    qcontrol::ExecAction stdin_cb(Box&, const qcontrol::StdinEvent&) { throw std::runtime_error("stdin failed"); }

    void exit_cb(Box&, const qcontrol::ExitEvent&) { Box::log.push_back(0); }
};

struct ExecThrowExit {
    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) { return qcontrol::track(Box{1}); }

    void exit_cb(Box&, const qcontrol::ExitEvent&) {
        Box::log.push_back(0);
        throw std::runtime_error("exit failed");
    }
};

struct ExecOpenOnly {
    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) { return qcontrol::track(Box{4}); }
};

struct ExecPass {
    static int reads;

    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) { return qcontrol::pass; }

    qcontrol::ExecAction stdin_cb(Box&, const qcontrol::StdinEvent&) {
        ++reads;
        return qcontrol::block;
    }
};

int ExecPass::reads = 0;

struct ExecStateA;
struct ExecStateB;

struct TwoExecStates {
    qcontrol::ExecAction stdin_cb(ExecStateA&, const qcontrol::StdinEvent&);
    qcontrol::ExecAction stdout_cb(ExecStateB&, const qcontrol::StdoutEvent&);
};

struct ExecMixed {
    qcontrol::ExecAction stdin_cb(const qcontrol::StdinEvent&);
    qcontrol::ExecAction stdout_cb(Box&, const qcontrol::StdoutEvent&);
};

template <class T>
constexpr bool mixes_exec_state() {
    return requires { qcontrol::plugin<T>("mix").on_exec_stdin(&T::stdin_cb).on_exec_stdout(&T::stdout_cb); };
}

struct NetObserve {
    explicit NetObserve(void (*fn)(int) noexcept) { qcontrol::detail::net_release_observer = fn; }
    ~NetObserve() { qcontrol::detail::net_release_observer = nullptr; }
};

struct NetTrack {
    static int next_id;
    static int reads;
    static Box* seen;

    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) { return qcontrol::track(Box{next_id++}); }

    qcontrol::AcceptResult accept(const qcontrol::AcceptEvent&) { return qcontrol::track(Box{next_id++}); }

    qcontrol::NetAction send(Box& box, const qcontrol::SendEvent&) {
        ++reads;
        seen = &box;
        return qcontrol::pass;
    }

    void close(Box&, const qcontrol::CloseEvent&) { Box::log.push_back(0); }
};

int NetTrack::next_id = 1;
int NetTrack::reads = 0;
Box* NetTrack::seen = nullptr;

struct NetThrowSend {
    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) { return qcontrol::track(Box{1}); }

    qcontrol::NetAction send(Box&, const qcontrol::SendEvent&) { throw std::runtime_error("send failed"); }

    void close(Box&, const qcontrol::CloseEvent&) { Box::log.push_back(0); }
};

struct NetThrowClose {
    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) { return qcontrol::track(Box{1}); }

    void close(Box&, const qcontrol::CloseEvent&) {
        Box::log.push_back(0);
        throw std::runtime_error("close failed");
    }
};

struct NetOpenOnly {
    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) { return qcontrol::track(Box{4}); }
};

struct NetAcceptOnly {
    qcontrol::AcceptResult accept(const qcontrol::AcceptEvent&) { return qcontrol::track(Box{5}); }
};

struct NetPass {
    static int reads;

    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) { return qcontrol::pass; }

    qcontrol::NetAction send(Box&, const qcontrol::SendEvent&) {
        ++reads;
        return qcontrol::block;
    }
};

int NetPass::reads = 0;

struct NetNoUser {
    static int reads;

    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) {
        return qcontrol::ConnectResult::session(qcontrol::NetSession::build());
    }

    qcontrol::NetAction send(Box&, const qcontrol::SendEvent&) {
        ++reads;
        return qcontrol::pass;
    }
};

int NetNoUser::reads = 0;

struct NetStateA;
struct NetStateB;

struct TwoNetStates {
    qcontrol::NetAction send(NetStateA&, const qcontrol::SendEvent&);
    qcontrol::NetAction recv(NetStateB&, const qcontrol::RecvEvent&);
};

struct NetMixed {
    qcontrol::NetAction send(const qcontrol::SendEvent&);
    qcontrol::NetAction recv(Box&, const qcontrol::RecvEvent&);
};

template <class T>
constexpr bool mixes_net_state() {
    return requires { qcontrol::plugin<T>("mix").on_net_send(&T::send).on_net_recv(&T::recv); };
}

struct HttpObserve {
    explicit HttpObserve(void (*fn)(int) noexcept) { qcontrol::detail::http_release_observer = fn; }
    ~HttpObserve() { qcontrol::detail::http_release_observer = nullptr; }
};

struct HttpTrack {
    static int next_id;
    static int reads;
    static Box* seen;

    qcontrol::HttpRequestAction request(const qcontrol::HttpRequestEvent&) {
        return qcontrol::track(Box{next_id++});
    }

    qcontrol::HttpAction response(Box& box, const qcontrol::HttpResponseEvent&) {
        ++reads;
        seen = &box;
        return qcontrol::pass;
    }

    void done(Box& box, const qcontrol::HttpMessageDoneEvent&) {
        ++reads;
        seen = &box;
    }

    void close(Box&, const qcontrol::HttpExchangeCloseEvent&) { Box::log.push_back(0); }
};

int HttpTrack::next_id = 1;
int HttpTrack::reads = 0;
Box* HttpTrack::seen = nullptr;

struct HttpThrowBody {
    qcontrol::HttpRequestAction request(const qcontrol::HttpRequestEvent&) { return qcontrol::track(Box{1}); }

    qcontrol::HttpAction body(Box&, const qcontrol::HttpBodyEvent&) { throw std::runtime_error("body failed"); }

    void close(Box&, const qcontrol::HttpExchangeCloseEvent&) { Box::log.push_back(0); }
};

struct HttpThrowClose {
    qcontrol::HttpRequestAction request(const qcontrol::HttpRequestEvent&) { return qcontrol::track(Box{1}); }

    void close(Box&, const qcontrol::HttpExchangeCloseEvent&) {
        Box::log.push_back(0);
        throw std::runtime_error("close failed");
    }
};

struct HttpOpenOnly {
    qcontrol::HttpRequestAction request(const qcontrol::HttpRequestEvent&) { return qcontrol::track(Box{4}); }
};

struct HttpResponseOnly {
    qcontrol::HttpAction response(const qcontrol::HttpResponseEvent&) { return qcontrol::pass; }
};

struct HttpPass {
    static int reads;

    qcontrol::HttpRequestAction request(const qcontrol::HttpRequestEvent&) { return qcontrol::pass; }

    qcontrol::HttpAction response(Box&, const qcontrol::HttpResponseEvent&) {
        ++reads;
        return qcontrol::block;
    }
};

int HttpPass::reads = 0;

struct HttpStateA;
struct HttpStateB;

struct TwoHttpStates {
    qcontrol::HttpAction body(HttpStateA&, const qcontrol::HttpBodyEvent&);
    qcontrol::HttpAction response(HttpStateB&, const qcontrol::HttpResponseEvent&);
};

struct HttpMixed {
    qcontrol::HttpAction body(const qcontrol::HttpBodyEvent&);
    qcontrol::HttpAction response(Box&, const qcontrol::HttpResponseEvent&);
};

template <class T>
constexpr bool mixes_http_state() {
    return requires {
        qcontrol::plugin<T>("mix").on_http_request_body(&T::body).on_http_response(&T::response);
    };
}

struct WsTrack {
    static int next_id;
    static int reads;
    static int seen_id;

    qcontrol::StreamAction open(const qcontrol::WebSocketOpenEvent&) { return qcontrol::track(Box{next_id++}); }

    qcontrol::StreamAction send(Box& box, const qcontrol::WebSocketMessageEvent&) {
        ++reads;
        seen_id = box.id;
        if (reads == 1) {
            return qcontrol::pass;
        }
        return qcontrol::track(Box{next_id++});
    }

    void close(Box&, const qcontrol::WebSocketCloseEvent&) { Box::log.push_back(0); }
};

int WsTrack::next_id = 1;
int WsTrack::reads = 0;
int WsTrack::seen_id = 0;

struct WsThrowSend {
    qcontrol::StreamAction open(const qcontrol::WebSocketOpenEvent&) { return qcontrol::track(Box{1}); }

    qcontrol::StreamAction send(Box&, const qcontrol::WebSocketMessageEvent&) {
        throw std::runtime_error("send failed");
    }

    void close(Box&, const qcontrol::WebSocketCloseEvent&) { Box::log.push_back(0); }
};

struct WsThrowClose {
    qcontrol::StreamAction open(const qcontrol::WebSocketOpenEvent&) { return qcontrol::track(Box{1}); }

    void close(Box&, const qcontrol::WebSocketCloseEvent&) {
        Box::log.push_back(0);
        throw std::runtime_error("close failed");
    }
};

struct WsOpenOnly {
    qcontrol::StreamAction open(const qcontrol::WebSocketOpenEvent&) { return qcontrol::track(Box{4}); }
};

struct WsPass {
    static int reads;

    qcontrol::StreamAction open(const qcontrol::WebSocketOpenEvent&) { return qcontrol::pass; }

    qcontrol::StreamAction send(Box&, const qcontrol::WebSocketMessageEvent&) {
        ++reads;
        return qcontrol::block;
    }
};

int WsPass::reads = 0;

struct SseReplace {
    static int next_id;

    qcontrol::StreamAction open(const qcontrol::SseOpenEvent&) { return qcontrol::track(Box{next_id++}); }

    qcontrol::StreamAction event(Box&, const qcontrol::SseEvent&) { return qcontrol::track(Box{next_id++}); }

    void close(Box&, const qcontrol::SseCloseEvent&) { Box::log.push_back(0); }
};

int SseReplace::next_id = 1;

struct WsStateA;
struct WsStateB;

struct TwoWsStates {
    qcontrol::StreamAction send(WsStateA&, const qcontrol::WebSocketMessageEvent&);
    qcontrol::StreamAction recv(WsStateB&, const qcontrol::WebSocketMessageEvent&);
};

struct WsMixed {
    qcontrol::StreamAction send(const qcontrol::WebSocketMessageEvent&);
    qcontrol::StreamAction recv(Box&, const qcontrol::WebSocketMessageEvent&);
};

template <class T>
constexpr bool mixes_ws_state() {
    return requires { qcontrol::plugin<T>("mix").on_websocket_send(&T::send).on_websocket_recv(&T::recv); };
}

struct SseStateA;
struct SseStateB;

struct TwoSseStates {
    qcontrol::StreamAction event(SseStateA&, const qcontrol::SseEvent&);
    qcontrol::StreamAction close(SseStateB&, const qcontrol::SseCloseEvent&);
};

template <class T>
constexpr bool mixes_sse_state() {
    return requires { qcontrol::plugin<T>("mix").on_sse_event(&T::event).on_sse_close(&T::close); };
}

qcontrol_file_open_event_t open_event() {
    qcontrol_file_open_event_t event{};
    event.result = 3;
    return event;
}

}  // namespace

static_assert(!mixes_file_state<TwoStates>());
static_assert(!mixes_exec_state<TwoExecStates>());
static_assert(!mixes_exec_state<ExecMixed>());
static_assert(!mixes_net_state<TwoNetStates>());
static_assert(!mixes_net_state<NetMixed>());
static_assert(!mixes_http_state<TwoHttpStates>());
static_assert(!mixes_http_state<HttpMixed>());
static_assert(!mixes_ws_state<TwoWsStates>());
static_assert(!mixes_ws_state<WsMixed>());
static_assert(!mixes_sse_state<TwoSseStates>());
// A non-dependent requires-expression is a hard error on this compiler when
// the construction is ill-formed. The check stays in a template so a missing
// track factory makes the requirement false.
template <class Action, class T>
constexpr bool accepts_track() {
    return requires(T value) { Action(qcontrol::track(std::move(value))); };
}

static_assert(!accepts_track<qcontrol::FileAction, int>());
static_assert(!accepts_track<qcontrol::ExecAction, int>());
static_assert(!accepts_track<qcontrol::NetAction, int>());
static_assert(!accepts_track<qcontrol::HttpAction, int>());

TEST(FileSession, TrackPassesTheSameObjectBack) {
    Box::alive = 0;
    Box::log.clear();
    TrackPlugin::next_id = 1;
    TrackPlugin::reads = 0;
    TrackPlugin::seen = nullptr;

    const auto desc = qcontrol::plugin<TrackPlugin>("track")
                          .on_file_open(&TrackPlugin::open)
                          .on_file_read(&TrackPlugin::read)
                          .on_file_close(&TrackPlugin::close)
                          .descriptor();
    qcontrol_file_open_event_t opened = open_event();
    const qcontrol_file_action_t first = desc.on_file_open(&opened);
    const qcontrol_file_action_t second = desc.on_file_open(&opened);
    ASSERT_EQ(first.type, QCONTROL_FILE_ACTION_STATE);
    ASSERT_EQ(second.type, QCONTROL_FILE_ACTION_STATE);
    ASSERT_NE(first.state, nullptr);
    ASSERT_NE(second.state, nullptr);
    EXPECT_NE(first.state, second.state);

    auto* first_owner = static_cast<qcontrol::detail::file_owner*>(first.state);
    auto* second_owner = static_cast<qcontrol::detail::file_owner*>(second.state);
    auto* first_box = static_cast<Box*>(first_owner->user);
    auto* second_box = static_cast<Box*>(second_owner->user);
    ASSERT_NE(first_box, nullptr);
    ASSERT_NE(second_box, nullptr);
    EXPECT_NE(first_box, second_box);
    EXPECT_EQ(Box::alive, 2);

    qcontrol_file_read_event_t read{};
    const qcontrol_file_action_t seen = desc.on_file_read(first.state, &read);
    EXPECT_EQ(seen.type, QCONTROL_FILE_ACTION_PASS);
    EXPECT_EQ(TrackPlugin::reads, 1);
    EXPECT_EQ(TrackPlugin::seen, first_box);

    const qcontrol_file_action_t missing = desc.on_file_read(nullptr, &read);
    EXPECT_EQ(missing.type, QCONTROL_FILE_ACTION_PASS);
    EXPECT_EQ(TrackPlugin::reads, 1);

    Observe guard(observe);
    Box::log.clear();
    qcontrol_file_close_event_t closed{};
    desc.on_file_close(first.state, &closed);
    EXPECT_EQ(Box::alive, 1);
    EXPECT_EQ(second_box->id, 2);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[1], 1);
    EXPECT_EQ(Box::log[2], 9);
    EXPECT_EQ(Box::log[3], 2);
    EXPECT_EQ(Box::log[4], 3);

    desc.on_file_close(second.state, &closed);
    EXPECT_EQ(Box::alive, 0);
}

TEST(FileSession, SessionStateIsTheObjectReadSees) {
    Box::alive = 0;
    Box::log.clear();
    SessionPlugin::next_id = 11;
    SessionPlugin::seen = nullptr;

    const auto desc = qcontrol::plugin<SessionPlugin>("session")
                          .on_file_open(&SessionPlugin::open)
                          .on_file_read(&SessionPlugin::read)
                          .on_file_close(&SessionPlugin::close)
                          .descriptor();
    qcontrol_file_open_event_t opened = open_event();
    const qcontrol_file_action_t action = desc.on_file_open(&opened);
    ASSERT_EQ(action.type, QCONTROL_FILE_ACTION_SESSION);
    auto* box = static_cast<Box*>(static_cast<qcontrol::detail::file_owner*>(action.session.state)->user);
    ASSERT_NE(box, nullptr);

    qcontrol_file_read_event_t read{};
    const qcontrol_file_action_t result = desc.on_file_read(action.session.state, &read);
    EXPECT_EQ(result.type, QCONTROL_FILE_ACTION_BLOCK);
    EXPECT_EQ(result.errno_val, EACCES);
    EXPECT_EQ(SessionPlugin::seen, box);

    Observe guard(observe);
    Box::log.clear();
    qcontrol_file_close_event_t closed{};
    desc.on_file_close(action.session.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_GE(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);
}

TEST(FileSession, MissingCloseStillDestroysTheObject) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<OpenOnly>("open-only").on_file_open(&OpenOnly::open).descriptor();
    ASSERT_NE(desc.on_file_close, nullptr);

    qcontrol_file_open_event_t opened = open_event();
    const qcontrol_file_action_t action = desc.on_file_open(&opened);
    EXPECT_EQ(Box::alive, 1);

    Observe guard(observe);
    Box::log.clear();
    qcontrol_file_close_event_t closed{};
    desc.on_file_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[0], 1);
    EXPECT_EQ(Box::log[1], 9);
    EXPECT_EQ(Box::log[2], 2);
    EXPECT_EQ(Box::log[3], 3);
}

TEST(FileSession, PassStoresNothingAndSkipsTheMember) {
    PassPlugin::reads = 0;
    Box::alive = 0;
    const auto desc = qcontrol::plugin<PassPlugin>("pass")
                          .on_file_open(&PassPlugin::open)
                          .on_file_read(&PassPlugin::read)
                          .descriptor();
    qcontrol_file_open_event_t opened = open_event();
    const qcontrol_file_action_t action = desc.on_file_open(&opened);
    EXPECT_EQ(action.type, QCONTROL_FILE_ACTION_PASS);
    EXPECT_EQ(action.state, nullptr);
    EXPECT_EQ(Box::alive, 0);

    qcontrol_file_read_event_t read{};
    const qcontrol_file_action_t skipped = desc.on_file_read(nullptr, &read);
    EXPECT_EQ(skipped.type, QCONTROL_FILE_ACTION_PASS);
    EXPECT_EQ(PassPlugin::reads, 0);
}

TEST(FileSession, ThrowFromReadAndCloseStillFrees) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<ThrowRead>("throw-read")
                          .on_file_open(&ThrowRead::open)
                          .on_file_read(&ThrowRead::read)
                          .on_file_close(&ThrowRead::close)
                          .descriptor();
    qcontrol_file_open_event_t opened = open_event();
    const qcontrol_file_action_t action = desc.on_file_open(&opened);
    qcontrol_file_read_event_t read{};
    const qcontrol_file_action_t passed = desc.on_file_read(action.state, &read);
    EXPECT_EQ(passed.type, QCONTROL_FILE_ACTION_PASS);
    EXPECT_EQ(Box::alive, 1);

    Observe guard(observe);
    Box::log.clear();
    qcontrol_file_close_event_t closed{};
    desc.on_file_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);

    Box::alive = 0;
    Box::log.clear();
    const auto closer = qcontrol::plugin<ThrowClose>("throw-close")
                            .on_file_open(&ThrowClose::open)
                            .on_file_close(&ThrowClose::close)
                            .descriptor();
    const qcontrol_file_action_t again = closer.on_file_open(&opened);
    Observe again_guard(observe);
    Box::log.clear();
    closer.on_file_close(again.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);
}

TEST(ExecSession, TrackPassesTheSameObjectBack) {
    Box::alive = 0;
    Box::log.clear();
    ExecTrack::next_id = 1;
    ExecTrack::reads = 0;
    ExecTrack::seen = nullptr;

    const auto desc = qcontrol::plugin<ExecTrack>("exec-track")
                          .on_exec(&ExecTrack::exec)
                          .on_exec_stdin(&ExecTrack::stdin_cb)
                          .on_exec_exit(&ExecTrack::exit_cb)
                          .descriptor();
    qcontrol_exec_event_t spawned{};
    const qcontrol_exec_action_t first = desc.on_exec(&spawned);
    const qcontrol_exec_action_t second = desc.on_exec(&spawned);
    ASSERT_EQ(first.type, QCONTROL_EXEC_ACTION_STATE);
    ASSERT_EQ(second.type, QCONTROL_EXEC_ACTION_STATE);
    ASSERT_NE(first.state, nullptr);
    ASSERT_NE(second.state, nullptr);
    EXPECT_NE(first.state, second.state);

    auto* first_box = static_cast<Box*>(static_cast<qcontrol::detail::exec_owner*>(first.state)->user);
    auto* second_box = static_cast<Box*>(static_cast<qcontrol::detail::exec_owner*>(second.state)->user);
    ASSERT_NE(first_box, nullptr);
    ASSERT_NE(second_box, nullptr);
    EXPECT_NE(first_box, second_box);
    EXPECT_EQ(Box::alive, 2);

    qcontrol_exec_stdin_event_t in{};
    const qcontrol_exec_action_t seen = desc.on_exec_stdin(first.state, &in);
    EXPECT_EQ(seen.type, QCONTROL_EXEC_ACTION_PASS);
    EXPECT_EQ(ExecTrack::reads, 1);
    EXPECT_EQ(ExecTrack::seen, first_box);

    const qcontrol_exec_action_t missing = desc.on_exec_stdin(nullptr, &in);
    EXPECT_EQ(missing.type, QCONTROL_EXEC_ACTION_PASS);
    EXPECT_EQ(ExecTrack::reads, 1);

    ExecObserve guard(observe);
    Box::log.clear();
    qcontrol_exec_exit_event_t exited{};
    desc.on_exec_exit(first.state, &exited);
    EXPECT_EQ(Box::alive, 1);
    EXPECT_EQ(second_box->id, 2);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[1], 1);
    EXPECT_EQ(Box::log[2], 9);
    EXPECT_EQ(Box::log[3], 2);
    EXPECT_EQ(Box::log[4], 3);

    desc.on_exec_exit(second.state, &exited);
    EXPECT_EQ(Box::alive, 0);
}

TEST(ExecSession, MissingExitStillDestroysTheObject) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<ExecOpenOnly>("exec-open").on_exec(&ExecOpenOnly::exec).descriptor();
    EXPECT_NE(desc.on_exec_exit, nullptr);
    qcontrol_exec_event_t spawned{};
    const qcontrol_exec_action_t action = desc.on_exec(&spawned);
    EXPECT_EQ(Box::alive, 1);

    ExecObserve guard(observe);
    Box::log.clear();
    qcontrol_exec_exit_event_t exited{};
    desc.on_exec_exit(action.state, &exited);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[0], 1);
    EXPECT_EQ(Box::log[1], 9);
    EXPECT_EQ(Box::log[2], 2);
    EXPECT_EQ(Box::log[3], 3);
}

TEST(ExecSession, PassStoresNothingAndSkipsTheMember) {
    Box::alive = 0;
    ExecPass::reads = 0;
    const auto desc = qcontrol::plugin<ExecPass>("exec-pass")
                          .on_exec(&ExecPass::exec)
                          .on_exec_stdin(&ExecPass::stdin_cb)
                          .descriptor();
    qcontrol_exec_event_t spawned{};
    const qcontrol_exec_action_t action = desc.on_exec(&spawned);
    EXPECT_EQ(action.type, QCONTROL_EXEC_ACTION_PASS);
    EXPECT_EQ(action.state, nullptr);
    EXPECT_EQ(Box::alive, 0);

    qcontrol_exec_stdin_event_t in{};
    const qcontrol_exec_action_t skipped = desc.on_exec_stdin(nullptr, &in);
    EXPECT_EQ(skipped.type, QCONTROL_EXEC_ACTION_PASS);
    EXPECT_EQ(ExecPass::reads, 0);
}

TEST(ExecSession, ThrowFromStdinAndExitStillFrees) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<ExecThrowStdin>("exec-throw")
                          .on_exec(&ExecThrowStdin::exec)
                          .on_exec_stdin(&ExecThrowStdin::stdin_cb)
                          .on_exec_exit(&ExecThrowStdin::exit_cb)
                          .descriptor();
    qcontrol_exec_event_t spawned{};
    const qcontrol_exec_action_t action = desc.on_exec(&spawned);
    qcontrol_exec_stdin_event_t in{};
    const qcontrol_exec_action_t passed = desc.on_exec_stdin(action.state, &in);
    EXPECT_EQ(passed.type, QCONTROL_EXEC_ACTION_PASS);
    EXPECT_EQ(Box::alive, 1);

    ExecObserve guard(observe);
    Box::log.clear();
    qcontrol_exec_exit_event_t exited{};
    desc.on_exec_exit(action.state, &exited);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);

    Box::alive = 0;
    Box::log.clear();
    const auto closer = qcontrol::plugin<ExecThrowExit>("exec-throw-exit")
                            .on_exec(&ExecThrowExit::exec)
                            .on_exec_exit(&ExecThrowExit::exit_cb)
                            .descriptor();
    const qcontrol_exec_action_t again = closer.on_exec(&spawned);
    ExecObserve again_guard(observe);
    Box::log.clear();
    closer.on_exec_exit(again.state, &exited);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);
}

TEST(NetSession, TrackPassesTheSameObjectBack) {
    Box::alive = 0;
    Box::log.clear();
    NetTrack::next_id = 1;
    NetTrack::reads = 0;
    NetTrack::seen = nullptr;

    const auto desc = qcontrol::plugin<NetTrack>("net-track")
                          .on_net_connect(&NetTrack::connect)
                          .on_net_accept(&NetTrack::accept)
                          .on_net_send(&NetTrack::send)
                          .on_net_close(&NetTrack::close)
                          .descriptor();
    qcontrol_net_connect_event_t connected{};
    const qcontrol_net_action_t first = desc.on_net_connect(&connected);
    const qcontrol_net_action_t second = desc.on_net_connect(&connected);
    qcontrol_net_accept_event_t accepted{};
    const qcontrol_net_action_t third = desc.on_net_accept(&accepted);
    ASSERT_EQ(first.type, QCONTROL_NET_ACTION_STATE);
    ASSERT_EQ(second.type, QCONTROL_NET_ACTION_STATE);
    ASSERT_EQ(third.type, QCONTROL_NET_ACTION_STATE);
    ASSERT_NE(first.state, nullptr);
    ASSERT_NE(second.state, nullptr);
    ASSERT_NE(third.state, nullptr);
    EXPECT_NE(first.state, second.state);
    EXPECT_NE(first.state, third.state);

    auto* first_box = static_cast<Box*>(static_cast<qcontrol::detail::net_owner*>(first.state)->user);
    auto* second_box = static_cast<Box*>(static_cast<qcontrol::detail::net_owner*>(second.state)->user);
    auto* third_box = static_cast<Box*>(static_cast<qcontrol::detail::net_owner*>(third.state)->user);
    ASSERT_NE(first_box, nullptr);
    ASSERT_NE(second_box, nullptr);
    ASSERT_NE(third_box, nullptr);
    EXPECT_NE(first_box, second_box);
    EXPECT_EQ(Box::alive, 3);

    qcontrol_net_send_event_t sent{};
    const qcontrol_net_action_t seen = desc.on_net_send(first.state, &sent);
    EXPECT_EQ(seen.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(NetTrack::reads, 1);
    EXPECT_EQ(NetTrack::seen, first_box);

    const qcontrol_net_action_t missing = desc.on_net_send(nullptr, &sent);
    EXPECT_EQ(missing.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(NetTrack::reads, 1);

    NetObserve guard(observe);
    Box::log.clear();
    qcontrol_net_close_event_t closed{};
    desc.on_net_close(first.state, &closed);
    EXPECT_EQ(Box::alive, 2);
    EXPECT_EQ(second_box->id, 2);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[1], 1);
    EXPECT_EQ(Box::log[2], 9);
    EXPECT_EQ(Box::log[3], 2);
    EXPECT_EQ(Box::log[4], 3);

    desc.on_net_close(second.state, &closed);
    desc.on_net_close(third.state, &closed);
    EXPECT_EQ(Box::alive, 0);
}

TEST(NetSession, MissingCloseStillDestroysTheObject) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<NetOpenOnly>("net-open").on_net_connect(&NetOpenOnly::connect).descriptor();
    EXPECT_NE(desc.on_net_close, nullptr);
    qcontrol_net_connect_event_t connected{};
    const qcontrol_net_action_t action = desc.on_net_connect(&connected);
    EXPECT_EQ(Box::alive, 1);

    NetObserve guard(observe);
    Box::log.clear();
    qcontrol_net_close_event_t closed{};
    desc.on_net_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[0], 1);
    EXPECT_EQ(Box::log[1], 9);
    EXPECT_EQ(Box::log[2], 2);
    EXPECT_EQ(Box::log[3], 3);

    Box::alive = 0;
    Box::log.clear();
    const auto accepted =
        qcontrol::plugin<NetAcceptOnly>("net-accept").on_net_accept(&NetAcceptOnly::accept).descriptor();
    EXPECT_NE(accepted.on_net_close, nullptr);
    qcontrol_net_accept_event_t inbound{};
    const qcontrol_net_action_t inbound_action = accepted.on_net_accept(&inbound);
    EXPECT_EQ(Box::alive, 1);
    NetObserve accept_guard(observe);
    Box::log.clear();
    accepted.on_net_close(inbound_action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[0], 1);
    EXPECT_EQ(Box::log[1], 9);
}

TEST(NetSession, PassStoresNothingAndSkipsTheMember) {
    NetPass::reads = 0;
    Box::alive = 0;
    const auto desc = qcontrol::plugin<NetPass>("net-pass")
                          .on_net_connect(&NetPass::connect)
                          .on_net_send(&NetPass::send)
                          .descriptor();
    qcontrol_net_connect_event_t connected{};
    const qcontrol_net_action_t action = desc.on_net_connect(&connected);
    EXPECT_EQ(action.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(action.state, nullptr);
    EXPECT_EQ(Box::alive, 0);

    qcontrol_net_send_event_t sent{};
    const qcontrol_net_action_t skipped = desc.on_net_send(nullptr, &sent);
    EXPECT_EQ(skipped.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(NetPass::reads, 0);

    NetNoUser::reads = 0;
    const auto bare = qcontrol::plugin<NetNoUser>("net-bare")
                          .on_net_connect(&NetNoUser::connect)
                          .on_net_send(&NetNoUser::send)
                          .descriptor();
    const qcontrol_net_action_t session = bare.on_net_connect(&connected);
    ASSERT_EQ(session.type, QCONTROL_NET_ACTION_SESSION);
    const qcontrol_net_action_t ignored = bare.on_net_send(session.session.state, &sent);
    EXPECT_EQ(ignored.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(NetNoUser::reads, 0);
    qcontrol::detail::release_net_owner(session.session.state);
}

TEST(NetSession, ThrowFromSendAndCloseStillFrees) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<NetThrowSend>("net-throw")
                          .on_net_connect(&NetThrowSend::connect)
                          .on_net_send(&NetThrowSend::send)
                          .on_net_close(&NetThrowSend::close)
                          .descriptor();
    qcontrol_net_connect_event_t connected{};
    const qcontrol_net_action_t action = desc.on_net_connect(&connected);
    qcontrol_net_send_event_t sent{};
    const qcontrol_net_action_t passed = desc.on_net_send(action.state, &sent);
    EXPECT_EQ(passed.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(Box::alive, 1);

    NetObserve guard(observe);
    Box::log.clear();
    qcontrol_net_close_event_t closed{};
    desc.on_net_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);

    Box::alive = 0;
    Box::log.clear();
    const auto closer = qcontrol::plugin<NetThrowClose>("net-throw-close")
                            .on_net_connect(&NetThrowClose::connect)
                            .on_net_close(&NetThrowClose::close)
                            .descriptor();
    const qcontrol_net_action_t again = closer.on_net_connect(&connected);
    NetObserve again_guard(observe);
    Box::log.clear();
    closer.on_net_close(again.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);
}

TEST(HttpSession, TrackPassesTheSameObjectBack) {
    Box::alive = 0;
    Box::log.clear();
    HttpTrack::next_id = 1;
    HttpTrack::reads = 0;
    HttpTrack::seen = nullptr;

    const auto desc = qcontrol::plugin<HttpTrack>("http-track")
                          .on_http_request(&HttpTrack::request)
                          .on_http_response(&HttpTrack::response)
                          .on_http_response_done(&HttpTrack::done)
                          .on_http_exchange_close(&HttpTrack::close)
                          .descriptor();
    qcontrol_http_request_event_t requested{};
    const qcontrol_http_action_t first = desc.on_http_request(&requested);
    const qcontrol_http_action_t second = desc.on_http_request(&requested);
    ASSERT_EQ(first.type, QCONTROL_HTTP_ACTION_STATE);
    ASSERT_EQ(second.type, QCONTROL_HTTP_ACTION_STATE);
    ASSERT_NE(first.state, nullptr);
    ASSERT_NE(second.state, nullptr);
    EXPECT_NE(first.state, second.state);

    auto* first_box = static_cast<Box*>(static_cast<qcontrol::detail::http_owner*>(first.state)->user);
    auto* second_box = static_cast<Box*>(static_cast<qcontrol::detail::http_owner*>(second.state)->user);
    ASSERT_NE(first_box, nullptr);
    ASSERT_NE(second_box, nullptr);
    EXPECT_NE(first_box, second_box);
    EXPECT_EQ(Box::alive, 2);

    qcontrol_http_response_event_t response{};
    const qcontrol_http_action_t seen = desc.on_http_response(first.state, &response);
    EXPECT_EQ(seen.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(seen.state, nullptr);
    qcontrol_http_message_done_event_t finished{};
    desc.on_http_response_done(first.state, &finished);
    EXPECT_EQ(HttpTrack::reads, 2);
    EXPECT_EQ(HttpTrack::seen, first_box);

    const qcontrol_http_action_t missing = desc.on_http_response(nullptr, &response);
    EXPECT_EQ(missing.type, QCONTROL_HTTP_ACTION_PASS);
    desc.on_http_response_done(nullptr, &finished);
    EXPECT_EQ(HttpTrack::reads, 2);

    HttpObserve guard(observe);
    Box::log.clear();
    qcontrol_http_exchange_close_event_t closed{};
    desc.on_http_exchange_close(first.state, &closed);
    EXPECT_EQ(Box::alive, 1);
    EXPECT_EQ(second_box->id, 2);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[1], 1);
    EXPECT_EQ(Box::log[2], 9);
    EXPECT_EQ(Box::log[3], 2);
    EXPECT_EQ(Box::log[4], 3);

    desc.on_http_exchange_close(second.state, &closed);
    EXPECT_EQ(Box::alive, 0);
}

TEST(HttpSession, MissingCloseStillDestroysTheObject) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<HttpOpenOnly>("http-open").on_http_request(&HttpOpenOnly::request).descriptor();
    EXPECT_NE(desc.on_http_exchange_close, nullptr);
    qcontrol_http_request_event_t requested{};
    const qcontrol_http_action_t action = desc.on_http_request(&requested);
    EXPECT_EQ(Box::alive, 1);

    HttpObserve guard(observe);
    Box::log.clear();
    qcontrol_http_exchange_close_event_t closed{};
    desc.on_http_exchange_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[0], 1);
    EXPECT_EQ(Box::log[1], 9);
    EXPECT_EQ(Box::log[2], 2);
    EXPECT_EQ(Box::log[3], 3);

    const auto response_only =
        qcontrol::plugin<HttpResponseOnly>("http-response").on_http_response(&HttpResponseOnly::response).descriptor();
    EXPECT_EQ(response_only.on_http_request, nullptr);
    EXPECT_EQ(response_only.on_http_exchange_close, nullptr);
}

TEST(HttpSession, PassStoresNothingAndSkipsTheMember) {
    HttpPass::reads = 0;
    Box::alive = 0;
    const auto desc = qcontrol::plugin<HttpPass>("http-pass")
                          .on_http_request(&HttpPass::request)
                          .on_http_response(&HttpPass::response)
                          .descriptor();
    qcontrol_http_request_event_t requested{};
    const qcontrol_http_action_t action = desc.on_http_request(&requested);
    EXPECT_EQ(action.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(action.state, nullptr);
    EXPECT_EQ(Box::alive, 0);

    qcontrol_http_response_event_t response{};
    const qcontrol_http_action_t skipped = desc.on_http_response(nullptr, &response);
    EXPECT_EQ(skipped.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(HttpPass::reads, 0);

    qcontrol::detail::http_owner empty;
    const qcontrol_http_action_t ignored = desc.on_http_response(&empty, &response);
    EXPECT_EQ(ignored.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(HttpPass::reads, 0);
}

TEST(HttpSession, ThrowFromBodyAndCloseStillFrees) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<HttpThrowBody>("http-throw")
                          .on_http_request(&HttpThrowBody::request)
                          .on_http_request_body(&HttpThrowBody::body)
                          .on_http_exchange_close(&HttpThrowBody::close)
                          .descriptor();
    qcontrol_http_request_event_t requested{};
    const qcontrol_http_action_t action = desc.on_http_request(&requested);
    qcontrol_http_body_event_t body{};
    const qcontrol_http_action_t passed = desc.on_http_request_body(action.state, &body);
    EXPECT_EQ(passed.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(Box::alive, 1);

    HttpObserve guard(observe);
    Box::log.clear();
    qcontrol_http_exchange_close_event_t closed{};
    desc.on_http_exchange_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);

    Box::alive = 0;
    Box::log.clear();
    const auto closer = qcontrol::plugin<HttpThrowClose>("http-throw-close")
                            .on_http_request(&HttpThrowClose::request)
                            .on_http_exchange_close(&HttpThrowClose::close)
                            .descriptor();
    const qcontrol_http_action_t again = closer.on_http_request(&requested);
    HttpObserve again_guard(observe);
    Box::log.clear();
    closer.on_http_exchange_close(again.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);
}

TEST(StreamSession, TrackPassesTheSameObjectThenReplaceFreesTheOldOne) {
    Box::alive = 0;
    Box::log.clear();
    WsTrack::next_id = 1;
    WsTrack::reads = 0;
    WsTrack::seen_id = 0;

    const auto desc = qcontrol::plugin<WsTrack>("ws-track")
                          .on_websocket_open(&WsTrack::open)
                          .on_websocket_send(&WsTrack::send)
                          .on_websocket_close(&WsTrack::close)
                          .descriptor();
    qcontrol_websocket_open_event_t opened{};
    const qcontrol_stream_action_t first = desc.on_websocket_open(&opened);
    const qcontrol_stream_action_t second = desc.on_websocket_open(&opened);
    ASSERT_EQ(first.type, QCONTROL_STREAM_ACTION_STATE);
    ASSERT_NE(first.state, second.state);
    EXPECT_EQ(Box::alive, 2);

    qcontrol_websocket_message_event_t message{};
    const qcontrol_stream_action_t kept = desc.on_websocket_send(first.state, &message);
    EXPECT_EQ(kept.type, QCONTROL_STREAM_ACTION_PASS);
    EXPECT_EQ(kept.state, nullptr);
    EXPECT_EQ(WsTrack::reads, 1);
    EXPECT_EQ(WsTrack::seen_id, 1);
    EXPECT_EQ(Box::alive, 2);

    const qcontrol_stream_action_t skipped = desc.on_websocket_send(nullptr, &message);
    EXPECT_EQ(skipped.type, QCONTROL_STREAM_ACTION_PASS);
    EXPECT_EQ(WsTrack::reads, 1);

    struct Observe {
        explicit Observe(void (*fn)(int) noexcept) { qcontrol::detail::stream_release_observer = fn; }
        ~Observe() { qcontrol::detail::stream_release_observer = nullptr; }
    } guard(observe);
    Box::log.clear();
    const qcontrol_stream_action_t replaced = desc.on_websocket_send(first.state, &message);
    EXPECT_EQ(replaced.type, QCONTROL_STREAM_ACTION_STATE);
    ASSERT_NE(replaced.state, nullptr);
    EXPECT_NE(replaced.state, first.state);
    auto* newer = static_cast<Box*>(static_cast<qcontrol::detail::stream_owner*>(replaced.state)->user);
    ASSERT_NE(newer, nullptr);
    EXPECT_EQ(newer->id, 3);
    EXPECT_EQ(WsTrack::seen_id, 1);
    EXPECT_EQ(Box::alive, 2);
    ASSERT_GE(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[Box::log.size() - 4], 1);
    EXPECT_EQ(Box::log[Box::log.size() - 3], 9);
    EXPECT_EQ(Box::log[Box::log.size() - 2], 2);
    EXPECT_EQ(Box::log[Box::log.size() - 1], 3);

    Box::log.clear();
    qcontrol_websocket_close_event_t closed{};
    desc.on_websocket_close(replaced.state, &closed);
    desc.on_websocket_close(second.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_GE(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[1], 1);
    EXPECT_EQ(Box::log[2], 9);
}

TEST(StreamSession, MissingCloseStillDestroysTheObject) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<WsOpenOnly>("ws-open").on_websocket_open(&WsOpenOnly::open).descriptor();
    EXPECT_NE(desc.on_websocket_close, nullptr);
    qcontrol_websocket_open_event_t opened{};
    const qcontrol_stream_action_t action = desc.on_websocket_open(&opened);
    EXPECT_EQ(Box::alive, 1);

    struct Observe {
        explicit Observe(void (*fn)(int) noexcept) { qcontrol::detail::stream_release_observer = fn; }
        ~Observe() { qcontrol::detail::stream_release_observer = nullptr; }
    } guard(observe);
    Box::log.clear();
    qcontrol_websocket_close_event_t closed{};
    desc.on_websocket_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[0], 1);
    EXPECT_EQ(Box::log[1], 9);
    EXPECT_EQ(Box::log[2], 2);
    EXPECT_EQ(Box::log[3], 3);
}

TEST(StreamSession, PassStoresNothingAndSkipsTheMember) {
    WsPass::reads = 0;
    Box::alive = 0;
    const auto desc = qcontrol::plugin<WsPass>("ws-pass")
                          .on_websocket_open(&WsPass::open)
                          .on_websocket_send(&WsPass::send)
                          .descriptor();
    qcontrol_websocket_open_event_t opened{};
    const qcontrol_stream_action_t action = desc.on_websocket_open(&opened);
    EXPECT_EQ(action.type, QCONTROL_STREAM_ACTION_PASS);
    EXPECT_EQ(action.state, nullptr);
    EXPECT_EQ(Box::alive, 0);

    qcontrol_websocket_message_event_t message{};
    const qcontrol_stream_action_t skipped = desc.on_websocket_send(nullptr, &message);
    EXPECT_EQ(skipped.type, QCONTROL_STREAM_ACTION_PASS);
    EXPECT_EQ(WsPass::reads, 0);

    qcontrol::detail::stream_owner empty;
    const qcontrol_stream_action_t ignored = desc.on_websocket_send(&empty, &message);
    EXPECT_EQ(ignored.type, QCONTROL_STREAM_ACTION_PASS);
    EXPECT_EQ(WsPass::reads, 0);
}

TEST(StreamSession, ThrowFromSendLeavesTheOldObjectAndCloseFreesIt) {
    Box::alive = 0;
    Box::log.clear();
    const auto desc = qcontrol::plugin<WsThrowSend>("ws-throw")
                          .on_websocket_open(&WsThrowSend::open)
                          .on_websocket_send(&WsThrowSend::send)
                          .on_websocket_close(&WsThrowSend::close)
                          .descriptor();
    qcontrol_websocket_open_event_t opened{};
    const qcontrol_stream_action_t action = desc.on_websocket_open(&opened);
    qcontrol_websocket_message_event_t message{};
    const qcontrol_stream_action_t passed = desc.on_websocket_send(action.state, &message);
    EXPECT_EQ(passed.type, QCONTROL_STREAM_ACTION_PASS);
    EXPECT_EQ(Box::alive, 1);

    struct Observe {
        explicit Observe(void (*fn)(int) noexcept) { qcontrol::detail::stream_release_observer = fn; }
        ~Observe() { qcontrol::detail::stream_release_observer = nullptr; }
    } guard(observe);
    Box::log.clear();
    qcontrol_websocket_close_event_t closed{};
    desc.on_websocket_close(action.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);

    Box::alive = 0;
    Box::log.clear();
    const auto closer = qcontrol::plugin<WsThrowClose>("ws-throw-close")
                            .on_websocket_open(&WsThrowClose::open)
                            .on_websocket_close(&WsThrowClose::close)
                            .descriptor();
    const qcontrol_stream_action_t again = closer.on_websocket_open(&opened);
    Box::log.clear();
    closer.on_websocket_close(again.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_EQ(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);
}

TEST(StreamSession, SseTrackReplacesThePreviousObject) {
    Box::alive = 0;
    Box::log.clear();
    SseReplace::next_id = 1;
    const auto desc = qcontrol::plugin<SseReplace>("sse-replace")
                          .on_sse_open(&SseReplace::open)
                          .on_sse_event(&SseReplace::event)
                          .on_sse_close(&SseReplace::close)
                          .descriptor();
    qcontrol_sse_open_event_t opened{};
    const qcontrol_stream_action_t action = desc.on_sse_open(&opened);
    EXPECT_EQ(Box::alive, 1);

    struct Observe {
        explicit Observe(void (*fn)(int) noexcept) { qcontrol::detail::stream_release_observer = fn; }
        ~Observe() { qcontrol::detail::stream_release_observer = nullptr; }
    } guard(observe);
    Box::log.clear();
    qcontrol_sse_event_record_t record{};
    const qcontrol_stream_action_t replaced = desc.on_sse_event(action.state, &record);
    EXPECT_EQ(replaced.type, QCONTROL_STREAM_ACTION_STATE);
    EXPECT_NE(replaced.state, action.state);
    EXPECT_EQ(Box::alive, 1);
    ASSERT_GE(Box::log.size(), 4u);
    EXPECT_EQ(Box::log[Box::log.size() - 4], 1);
    EXPECT_EQ(Box::log[Box::log.size() - 1], 3);

    Box::log.clear();
    qcontrol_sse_close_event_t closed{};
    desc.on_sse_close(replaced.state, &closed);
    EXPECT_EQ(Box::alive, 0);
    ASSERT_GE(Box::log.size(), 5u);
    EXPECT_EQ(Box::log[0], 0);
    EXPECT_EQ(Box::log[2], 9);
}

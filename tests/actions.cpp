/**
 * @file tests/actions.cpp
 * @brief C results for file pass, block, and session configuration.
 *
 * The tests call the C++ factories and read the C structs they publish.
 * A small host buffer stands in for the runtime so the transform order can
 * be walked the way the host walks it. File, exec, net, and HTTP actions are
 * covered. WebSocket and SSE actions are covered too. Nothing here loads a
 * plugin into qcontrol.
 */

#include <qcontrol/plugin.hpp>

#include <gtest/gtest.h>

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/**
 * A named builder's edit returns an lvalue. Initializing another object
 * from that lvalue would copy, and the copy is deleted, so the expression
 * is ill-formed. A temporary chain still moves.
 */
template <class T>
constexpr bool steals_named_prefix() {
    return requires(T& config) { T(config.prefix(std::string_view("a"))); };
}

template <class T>
constexpr bool moves_temporary_chain() {
    return requires { T(T{}.prefix(std::string_view("a")).suffix(std::string_view("b"))); };
}

template <class T>
constexpr bool steals_named_session() {
    return requires(T& session) { T(session.set_flags(1)); };
}

static_assert(!steals_named_prefix<qcontrol::FileRwConfig>());
static_assert(moves_temporary_chain<qcontrol::FileRwConfig>());
static_assert(!steals_named_prefix<qcontrol::ExecRwConfig>());
static_assert(moves_temporary_chain<qcontrol::ExecRwConfig>());
static_assert(!steals_named_prefix<qcontrol::NetRwConfig>());
static_assert(moves_temporary_chain<qcontrol::NetRwConfig>());
static_assert(!steals_named_session<qcontrol::FileSession>());

/**
 * Bytes the test owns, with the C operations the pipeline calls.
 * Unused operations stay null. The helpers in the C header skip a null one.
 */
struct Mem {
    std::string bytes;
};

std::size_t mem_len(void* context) { return static_cast<Mem*>(context)->bytes.size(); }

const char* mem_data(void* context) { return static_cast<Mem*>(context)->bytes.data(); }

void mem_prepend(void* context, const char* data, std::size_t len) {
    static_cast<Mem*>(context)->bytes.insert(0, data, len);
}

void mem_append(void* context, const char* data, std::size_t len) {
    static_cast<Mem*>(context)->bytes.append(data, len);
}

std::size_t mem_replace_all(void* context, const char* needle, std::size_t needle_len, const char* replacement,
                           std::size_t replacement_len) {
    if (needle == nullptr || needle_len == 0) {
        return 0;
    }
    std::string& bytes = static_cast<Mem*>(context)->bytes;
    std::size_t count = 0;
    std::size_t pos = 0;
    while ((pos = bytes.find(needle, pos, needle_len)) != std::string::npos) {
        bytes.replace(pos, needle_len, replacement, replacement_len);
        pos += replacement_len;
        ++count;
    }
    return count;
}

const qcontrol_buffer_ops_t kOps = {
    mem_len, mem_data, nullptr, nullptr, nullptr, nullptr, mem_prepend, mem_append, nullptr, mem_replace_all,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
};

/**
 * Walk prefix, replacements, the member, then suffix.
 * This is the order the host uses when it reads a read or write config.
 */
void apply_host_order(qcontrol_file_rw_config_t* config, void* state, qcontrol_file_ctx_t* ctx,
                      qcontrol_buffer_t* buffer) {
    if (config->prefix != nullptr && config->prefix_len > 0) {
        qcontrol_buffer_prepend(buffer, config->prefix, config->prefix_len);
    }
    if (config->replace != nullptr) {
        for (std::size_t i = 0; i < config->replace_count; ++i) {
            const qcontrol_file_pattern_t& pattern = config->replace[i];
            qcontrol_buffer_replace_all(buffer, pattern.needle, pattern.needle_len, pattern.replacement,
                                        pattern.replacement_len);
        }
    }
    if (config->transform != nullptr) {
        config->transform(state, ctx, buffer);
    }
    if (config->suffix != nullptr && config->suffix_len > 0) {
        qcontrol_buffer_append(buffer, config->suffix, config->suffix_len);
    }
}

struct Release {
    void* state = nullptr;
    ~Release() { qcontrol::detail::release_file_owner(state); }
};

struct Tag {
    int id = 0;
};

struct OrderPlugin {
    static int seen;
    static std::string mid;

    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) {
        return qcontrol::FileOpenResult::session(
            qcontrol::FileSession::build().state(Tag{7}).read(qcontrol::FileRwConfig{}
                                                                  .prefix("P:")
                                                                  .replace("a", "b")
                                                                  .suffix(":S")
                                                                  .transform(&OrderPlugin::xform)));
    }

    qcontrol::FileAction xform(Tag& tag, const qcontrol::FileContext&, qcontrol::Buffer& buffer) {
        seen = tag.id;
        mid = std::string(buffer.text());
        return qcontrol::pass;
    }
};

int OrderPlugin::seen = 0;
std::string OrderPlugin::mid;

struct PlainPlugin {
    static int calls;

    qcontrol::FileOpenResult open(const qcontrol::FileOpenEvent&) {
        return qcontrol::FileOpenResult::session(
            qcontrol::FileSession::build().read(qcontrol::FileRwConfig{}.transform(&PlainPlugin::xform)));
    }

    qcontrol::FileAction xform(const qcontrol::FileContext&, qcontrol::Buffer&) {
        ++calls;
        return qcontrol::pass;
    }
};

int PlainPlugin::calls = 0;

template <class T>
constexpr bool can_track_file_action() {
    return requires(T value) { qcontrol::FileAction(qcontrol::track(std::move(value))); };
}

template <class T>
constexpr bool can_track_file_op_action() {
    return requires(T value) { qcontrol::FileOpAction(qcontrol::track(std::move(value))); };
}

}  // namespace

static_assert(!can_track_file_action<int>());
static_assert(!can_track_file_op_action<int>());

TEST(FileActions, BlockCarriesEacces) {
    const qcontrol_file_action_t passed = qcontrol::FileOpenResult::pass().native();
    EXPECT_EQ(passed.type, QCONTROL_FILE_ACTION_PASS);
    EXPECT_EQ(passed.state, nullptr);

    const qcontrol_file_action_t blocked = qcontrol::FileOpenResult::block().native();
    EXPECT_EQ(blocked.type, QCONTROL_FILE_ACTION_BLOCK);
    EXPECT_EQ(blocked.errno_val, EACCES);

    const qcontrol_file_action_t specific = qcontrol::FileOpenResult::block_errno(5).native();
    EXPECT_EQ(specific.type, QCONTROL_FILE_ACTION_BLOCK_ERRNO);
    EXPECT_EQ(specific.errno_val, 5);

    const qcontrol_file_action_t read_block = qcontrol::FileAction::block().native();
    EXPECT_EQ(read_block.type, QCONTROL_FILE_ACTION_BLOCK);
    EXPECT_EQ(read_block.errno_val, EACCES);
    EXPECT_EQ(qcontrol::FileAction::block_errno(9).native().errno_val, 9);

    const qcontrol_file_op_action_t op_block = qcontrol::FileOpAction::block().native();
    EXPECT_EQ(op_block.type, QCONTROL_FILE_OP_ACTION_BLOCK);
    EXPECT_EQ(op_block.errno_val, EACCES);
    EXPECT_EQ(qcontrol::FileOpAction::pass().native().type, QCONTROL_FILE_OP_ACTION_PASS);
    EXPECT_EQ(qcontrol::FileOpAction::block_errno(4).native().errno_val, 4);
}

TEST(FileActions, TrackIsStateAndSessionIsSession) {
    Release state;
    const qcontrol_file_action_t tracked = qcontrol::FileOpenResult::track(Tag{3}).native();
    state.state = tracked.state;
    EXPECT_EQ(tracked.type, QCONTROL_FILE_ACTION_STATE);
    ASSERT_NE(tracked.state, nullptr);
    EXPECT_EQ(static_cast<qcontrol::detail::file_owner*>(tracked.state)->user == nullptr, false);

    Release session_state;
    const qcontrol_file_action_t session =
        qcontrol::FileOpenResult::session(qcontrol::FileSession::build()).native();
    session_state.state = session.session.state;
    EXPECT_EQ(session.type, QCONTROL_FILE_ACTION_SESSION);
    EXPECT_EQ(session.session.set_flags, QCONTROL_FILE_FLAGS_UNCHANGED);
    EXPECT_EQ(session.session.set_mode, 0u);
    EXPECT_EQ(session.session.set_path, nullptr);
    EXPECT_EQ(session.session.read, nullptr);
    EXPECT_EQ(session.session.write, nullptr);
}

TEST(FileActions, SessionKeepsPathFlagsAndPatternBytes) {
    std::string path = "next";
    std::string needle = "password";
    std::string replacement = "********";
    const auto secret = std::byte{'s'};
    const auto e = std::byte{'e'};
    const auto hidden = std::byte{'X'};
    const std::byte needle_bytes[] = {secret, e};
    const std::byte replacement_bytes[] = {hidden};
    const qcontrol::Pattern from_bytes(std::span<const std::byte>(needle_bytes, 2),
                                       std::span<const std::byte>(replacement_bytes, 1));

    qcontrol::FileRwConfig config;
    config.prefix(std::string("[FILTERED]")).suffix(std::string("!")).replace(needle, replacement).patterns(
        std::span<const qcontrol::Pattern>(&from_bytes, 1));

    auto session = qcontrol::FileSession::build().set_path(path).set_flags(3).set_mode(0644u).read(std::move(config));
    path[0] = 'X';
    needle[0] = 'X';
    replacement[0] = 'X';

    Release held;
    const qcontrol_file_action_t action = qcontrol::FileOpenResult::session(std::move(session)).native();
    held.state = action.session.state;
    EXPECT_EQ(action.type, QCONTROL_FILE_ACTION_SESSION);
    EXPECT_EQ(action.session.set_flags, 3);
    EXPECT_EQ(action.session.set_mode, 0644u);
    ASSERT_NE(action.session.set_path, nullptr);
    EXPECT_STREQ(action.session.set_path, "next");
    ASSERT_NE(action.session.read, nullptr);
    EXPECT_EQ(std::string_view(action.session.read->prefix, action.session.read->prefix_len), "[FILTERED]");
    EXPECT_EQ(std::string_view(action.session.read->suffix, action.session.read->suffix_len), "!");
    ASSERT_EQ(action.session.read->replace_count, 2u);
    EXPECT_EQ(std::string_view(action.session.read->replace[0].needle, action.session.read->replace[0].needle_len),
              "password");
    EXPECT_EQ(std::string_view(action.session.read->replace[0].replacement,
                               action.session.read->replace[0].replacement_len),
              "********");
    EXPECT_EQ(std::string_view(action.session.read->replace[1].needle, action.session.read->replace[1].needle_len),
              "se");
    EXPECT_EQ(action.session.read->replace[1].replacement_len, 1u);
    EXPECT_EQ(action.session.read->replace[1].replacement[0], 'X');

    std::string_view interior("a\0b", 3);
    EXPECT_THROW(qcontrol::FileSession::build().set_path(interior), std::invalid_argument);
}

TEST(FileActions, TransformOrderIsPrefixReplaceMemberSuffix) {
    OrderPlugin::seen = 0;
    OrderPlugin::mid.clear();
    const auto desc = qcontrol::plugin<OrderPlugin>("order").on_file_open(&OrderPlugin::open).descriptor();
    qcontrol_file_open_event_t open{};
    const qcontrol_file_action_t action = desc.on_file_open(&open);
    Release held;
    held.state = action.session.state;
    ASSERT_EQ(action.type, QCONTROL_FILE_ACTION_SESSION);
    ASSERT_NE(action.session.read, nullptr);
    ASSERT_NE(action.session.read->transform, nullptr);

    Mem mem;
    mem.bytes = "a";
    qcontrol_buffer_t buffer{&mem, &kOps};
    qcontrol_file_ctx_t ctx{};
    ctx.fd = 1;
    apply_host_order(action.session.read, action.session.state, &ctx, &buffer);

    EXPECT_EQ(OrderPlugin::seen, 7);
    EXPECT_EQ(OrderPlugin::mid, "P:b");
    EXPECT_EQ(mem.bytes, "P:b:S");
}

TEST(FileActions, TransformWithoutStateOmitsTheUserObject) {
    PlainPlugin::calls = 0;
    const auto desc = qcontrol::plugin<PlainPlugin>("plain").on_file_open(&PlainPlugin::open).descriptor();
    qcontrol_file_open_event_t open{};
    const qcontrol_file_action_t action = desc.on_file_open(&open);
    Release held;
    held.state = action.session.state;
    ASSERT_NE(action.session.read, nullptr);

    Mem mem;
    mem.bytes = "z";
    qcontrol_buffer_t buffer{&mem, &kOps};
    qcontrol_file_ctx_t ctx{};
    ASSERT_NE(action.session.read->transform, nullptr);
    const qcontrol_file_action_t transformed =
        action.session.read->transform(action.session.state, &ctx, &buffer);
    EXPECT_EQ(transformed.type, QCONTROL_FILE_ACTION_PASS);
    EXPECT_EQ(PlainPlugin::calls, 1);
    EXPECT_EQ(mem.bytes, "z");
}

namespace {

struct ExecRelease {
    void* state = nullptr;
    ~ExecRelease() { qcontrol::detail::release_exec_owner(state); }
};

void apply_exec_order(qcontrol_exec_rw_config_t* config, void* state, qcontrol_exec_ctx_t* ctx,
                      qcontrol_buffer_t* buffer) {
    if (config->prefix != nullptr && config->prefix_len > 0) {
        qcontrol_buffer_prepend(buffer, config->prefix, config->prefix_len);
    }
    if (config->replace != nullptr) {
        for (std::size_t i = 0; i < config->replace_count; ++i) {
            const qcontrol_exec_pattern_t& pattern = config->replace[i];
            qcontrol_buffer_replace_all(buffer, pattern.needle, pattern.needle_len, pattern.replacement,
                                        pattern.replacement_len);
        }
    }
    if (config->transform != nullptr) {
        config->transform(state, ctx, buffer);
    }
    if (config->suffix != nullptr && config->suffix_len > 0) {
        qcontrol_buffer_append(buffer, config->suffix, config->suffix_len);
    }
}

struct ExecOrder {
    static int seen;
    static std::string mid;

    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) {
        return qcontrol::ExecResult::session(
            qcontrol::ExecSession::build().state(Tag{7}).set_stdout(qcontrol::ExecRwConfig{}
                                                                    .prefix("P:")
                                                                    .replace("a", "b")
                                                                    .suffix(":S")
                                                                    .transform(&ExecOrder::xform)));
    }

    qcontrol::ExecAction xform(Tag& tag, const qcontrol::ExecContext&, qcontrol::Buffer& buffer) {
        seen = tag.id;
        mid = std::string(buffer.text());
        return qcontrol::pass;
    }
};

int ExecOrder::seen = 0;
std::string ExecOrder::mid;

struct ExecPlain {
    static int calls;

    qcontrol::ExecResult exec(const qcontrol::ExecEvent&) {
        return qcontrol::ExecResult::session(
            qcontrol::ExecSession::build().set_stdin(qcontrol::ExecRwConfig{}.transform(&ExecPlain::xform)));
    }

    qcontrol::ExecAction xform(const qcontrol::ExecContext&, qcontrol::Buffer& buffer) {
        ++calls;
        buffer.append("!");
        return qcontrol::pass;
    }
};

int ExecPlain::calls = 0;

template <class T>
constexpr bool can_track_exec_action() {
    return requires(T value) { qcontrol::ExecAction(qcontrol::track(std::move(value))); };
}

}  // namespace

static_assert(!can_track_exec_action<int>());

TEST(ExecActions, TrackIsStateAndSessionIsSession) {
    const qcontrol_exec_action_t passed = qcontrol::ExecResult::pass().native();
    EXPECT_EQ(passed.type, QCONTROL_EXEC_ACTION_PASS);
    EXPECT_EQ(passed.state, nullptr);

    const qcontrol_exec_action_t blocked = qcontrol::ExecResult::block().native();
    EXPECT_EQ(blocked.type, QCONTROL_EXEC_ACTION_BLOCK);
    EXPECT_EQ(blocked.errno_val, EACCES);
    EXPECT_EQ(qcontrol::ExecResult::block_errno(5).native().errno_val, 5);
    EXPECT_EQ(qcontrol::ExecAction::block().native().type, QCONTROL_EXEC_ACTION_BLOCK);
    EXPECT_EQ(qcontrol::ExecAction::block().native().errno_val, EACCES);
    EXPECT_EQ(qcontrol::ExecAction::block_errno(4).native().errno_val, 4);
    EXPECT_EQ(qcontrol::ExecAction::pass().native().type, QCONTROL_EXEC_ACTION_PASS);

    qcontrol::ExecResult tracked = qcontrol::ExecResult::track(Tag{3});
    const qcontrol_exec_action_t state = tracked.native();
    ExecRelease held;
    held.state = state.state;
    EXPECT_EQ(state.type, QCONTROL_EXEC_ACTION_STATE);
    ASSERT_NE(state.state, nullptr);
    EXPECT_NE(static_cast<qcontrol::detail::exec_owner*>(state.state)->user, nullptr);

    qcontrol::ExecResult opened = qcontrol::ExecResult::session(qcontrol::ExecSession::build());
    const qcontrol_exec_action_t session = opened.native();
    ExecRelease session_held;
    session_held.state = session.session.state;
    EXPECT_EQ(session.type, QCONTROL_EXEC_ACTION_SESSION);
    EXPECT_EQ(session.session.set_path, nullptr);
    EXPECT_EQ(session.session.set_argv, nullptr);
    EXPECT_EQ(session.session.prepend_argv, nullptr);
    EXPECT_EQ(session.session.append_argv, nullptr);
    EXPECT_EQ(session.session.set_env, nullptr);
    EXPECT_EQ(session.session.unset_env, nullptr);
    EXPECT_EQ(session.session.set_cwd, nullptr);
    EXPECT_EQ(session.session.has_set_uid, 0);
    EXPECT_EQ(session.session.has_set_gid, 0);
    EXPECT_EQ(session.session.stdin_config, nullptr);
    EXPECT_EQ(session.session.stdout_config, nullptr);
    EXPECT_EQ(session.session.stderr_config, nullptr);
}

TEST(ExecActions, SessionKeepsStringsAndRejectsNul) {
    std::string path = "bin";
    std::string arg = "echo";
    const std::string_view args[] = {arg};
    const std::string_view prepended[] = {"pre"};
    const std::string_view appended[] = {"post"};
    const std::pair<std::string_view, std::string_view> env[] = {{"A", "1"}};
    const std::string_view unset[] = {"GONE"};
    qcontrol::ExecResult result = qcontrol::ExecResult::session(
        qcontrol::ExecSession::build()
            .set_path(path)
            .set_argv(args)
            .prepend_argv(prepended)
            .append_argv(appended)
            .set_env(env)
            .unset_env(unset)
            .set_cwd("cwd")
            .set_uid(4)
            .set_gid(5)
            .set_stderr(qcontrol::ExecRwConfig{}.prefix("E")));
    path[0] = 'X';
    arg[0] = 'Y';
    const qcontrol_exec_action_t action = result.native();
    ExecRelease held;
    held.state = action.session.state;
    EXPECT_EQ(action.type, QCONTROL_EXEC_ACTION_SESSION);
    EXPECT_STREQ(action.session.set_path, "bin");
    ASSERT_NE(action.session.set_argv, nullptr);
    EXPECT_STREQ(action.session.set_argv[0], "echo");
    EXPECT_EQ(action.session.set_argv[1], nullptr);
    EXPECT_STREQ(action.session.prepend_argv[0], "pre");
    EXPECT_STREQ(action.session.append_argv[0], "post");
    EXPECT_STREQ(action.session.set_env[0], "A=1");
    EXPECT_STREQ(action.session.unset_env[0], "GONE");
    EXPECT_STREQ(action.session.set_cwd, "cwd");
    EXPECT_EQ(action.session.has_set_uid, 1);
    EXPECT_EQ(static_cast<unsigned>(action.session.set_uid), 4u);
    EXPECT_EQ(action.session.has_set_gid, 1);
    EXPECT_EQ(static_cast<unsigned>(action.session.set_gid), 5u);
    ASSERT_NE(action.session.stderr_config, nullptr);
    EXPECT_EQ(std::string_view(action.session.stderr_config->prefix, action.session.stderr_config->prefix_len), "E");

    const std::string_view interior[] = {std::string_view("a\0b", 3)};
    const std::pair<std::string_view, std::string_view> bad_env[] = {{std::string_view("a\0b", 3), "v"}};
    EXPECT_THROW(qcontrol::ExecSession::build().set_path(std::string_view("a\0b", 3)), std::invalid_argument);
    EXPECT_THROW(qcontrol::ExecSession::build().set_argv(interior), std::invalid_argument);
    EXPECT_THROW(qcontrol::ExecSession::build().prepend_argv(interior), std::invalid_argument);
    EXPECT_THROW(qcontrol::ExecSession::build().append_argv(interior), std::invalid_argument);
    EXPECT_THROW(qcontrol::ExecSession::build().set_env(bad_env), std::invalid_argument);
    EXPECT_THROW(qcontrol::ExecSession::build().unset_env(interior), std::invalid_argument);
    EXPECT_THROW(qcontrol::ExecSession::build().set_cwd(std::string_view("a\0b", 3)), std::invalid_argument);
}

TEST(ExecActions, TransformOrderIsPrefixReplaceMemberSuffix) {
    ExecOrder::seen = 0;
    ExecOrder::mid.clear();
    const auto desc = qcontrol::plugin<ExecOrder>("exec-order").on_exec(&ExecOrder::exec).descriptor();
    qcontrol_exec_event_t event{};
    const qcontrol_exec_action_t action = desc.on_exec(&event);
    ExecRelease held;
    held.state = action.session.state;
    ASSERT_EQ(action.type, QCONTROL_EXEC_ACTION_SESSION);
    ASSERT_NE(action.session.stdout_config, nullptr);

    Mem mem;
    mem.bytes = "a";
    qcontrol_buffer_t buffer{&mem, &kOps};
    qcontrol_exec_ctx_t ctx{};
    apply_exec_order(action.session.stdout_config, action.session.state, &ctx, &buffer);
    EXPECT_EQ(ExecOrder::seen, 7);
    EXPECT_EQ(ExecOrder::mid, "P:b");
    EXPECT_EQ(mem.bytes, "P:b:S");

    ExecPlain::calls = 0;
    const auto plain = qcontrol::plugin<ExecPlain>("exec-plain").on_exec(&ExecPlain::exec).descriptor();
    const qcontrol_exec_action_t plain_action = plain.on_exec(&event);
    ExecRelease plain_held;
    plain_held.state = plain_action.session.state;
    Mem plain_mem;
    plain_mem.bytes = "z";
    qcontrol_buffer_t plain_buffer{&plain_mem, &kOps};
    ASSERT_NE(plain_action.session.stdin_config, nullptr);
    const qcontrol_exec_action_t transformed =
        plain_action.session.stdin_config->transform(plain_action.session.state, &ctx, &plain_buffer);
    EXPECT_EQ(transformed.type, QCONTROL_EXEC_ACTION_PASS);
    EXPECT_EQ(ExecPlain::calls, 1);
    EXPECT_EQ(plain_mem.bytes, "z!");
}

namespace {

struct NetRelease {
    void* state = nullptr;
    ~NetRelease() { qcontrol::detail::release_net_owner(state); }
};

void apply_net_order(qcontrol_net_rw_config_t* config, void* state, qcontrol_net_ctx_t* ctx,
                     qcontrol_buffer_t* buffer) {
    if (config->prefix != nullptr && config->prefix_len > 0) {
        qcontrol_buffer_prepend(buffer, config->prefix, config->prefix_len);
    }
    if (config->replace != nullptr) {
        for (std::size_t i = 0; i < config->replace_count; ++i) {
            const qcontrol_net_pattern_t& pattern = config->replace[i];
            qcontrol_buffer_replace_all(buffer, pattern.needle, pattern.needle_len, pattern.replacement,
                                        pattern.replacement_len);
        }
    }
    if (config->transform != nullptr) {
        config->transform(state, ctx, buffer);
    }
    if (config->suffix != nullptr && config->suffix_len > 0) {
        qcontrol_buffer_append(buffer, config->suffix, config->suffix_len);
    }
}

struct NetOrder {
    static int seen;
    static std::string mid;

    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) {
        return qcontrol::ConnectResult::session(
            qcontrol::NetSession::build().state(Tag{7}).recv(qcontrol::NetRwConfig{}
                                                                 .prefix("P:")
                                                                 .replace("a", "b")
                                                                 .suffix(":S")
                                                                 .transform(&NetOrder::xform)));
    }

    qcontrol::NetAction xform(Tag& tag, const qcontrol::NetContext&, qcontrol::Buffer& buffer) {
        seen = tag.id;
        mid = std::string(buffer.text());
        return qcontrol::pass;
    }
};

int NetOrder::seen = 0;
std::string NetOrder::mid;

struct NetPlain {
    static int calls;

    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) {
        return qcontrol::ConnectResult::session(
            qcontrol::NetSession::build().send(qcontrol::NetRwConfig{}.transform(&NetPlain::xform)));
    }

    qcontrol::NetAction xform(const qcontrol::NetContext&, qcontrol::Buffer& buffer) {
        ++calls;
        buffer.append("!");
        return qcontrol::pass;
    }
};

int NetPlain::calls = 0;

struct NetRewrite {
    qcontrol::ConnectResult connect(const qcontrol::ConnectEvent&) {
        const qcontrol::Pattern replacements[] = {
            qcontrol::Pattern("hello", "hullo"),
            qcontrol::Pattern("server", "client"),
        };
        return qcontrol::ConnectResult::session(
            qcontrol::NetSession::build().recv(qcontrol::NetRwConfig{}.patterns(replacements)));
    }
};

template <class T>
constexpr bool can_track_net_action() {
    return requires(T value) { qcontrol::NetAction(qcontrol::track(std::move(value))); };
}

template <class T>
constexpr bool can_track_net_phase() {
    return requires(T value) { qcontrol::NetPhaseAction(qcontrol::track(std::move(value))); };
}

}  // namespace

static_assert(!can_track_net_action<int>());
static_assert(!can_track_net_phase<int>());

TEST(NetActions, TrackIsStateAndSessionIsSession) {
    const qcontrol_net_action_t passed = qcontrol::ConnectResult::pass().native();
    EXPECT_EQ(passed.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(passed.state, nullptr);

    const qcontrol_net_action_t blocked = qcontrol::ConnectResult::block().native();
    EXPECT_EQ(blocked.type, QCONTROL_NET_ACTION_BLOCK);
    EXPECT_EQ(blocked.errno_val, EACCES);
    EXPECT_EQ(qcontrol::ConnectResult::block_errno(5).native().errno_val, 5);
    EXPECT_EQ(qcontrol::AcceptResult::block().native().errno_val, EACCES);
    EXPECT_EQ(qcontrol::AcceptResult::block_errno(4).native().errno_val, 4);
    EXPECT_EQ(qcontrol::NetAction::block().native().type, QCONTROL_NET_ACTION_BLOCK);
    EXPECT_EQ(qcontrol::NetAction::block().native().errno_val, EACCES);
    EXPECT_EQ(qcontrol::NetAction::pass().native().state, nullptr);
    EXPECT_EQ(qcontrol::NetPhaseAction::block().native().type, QCONTROL_NET_PHASE_ACTION_BLOCK);
    EXPECT_EQ(qcontrol::NetPhaseAction::block().native().errno_val, EACCES);
    EXPECT_EQ(qcontrol::NetPhaseAction::block_errno(9).native().errno_val, 9);

    qcontrol::ConnectResult tracked = qcontrol::ConnectResult::track(Tag{3});
    const qcontrol_net_action_t state = tracked.native();
    NetRelease held;
    held.state = state.state;
    EXPECT_EQ(state.type, QCONTROL_NET_ACTION_STATE);
    ASSERT_NE(state.state, nullptr);
    EXPECT_NE(static_cast<qcontrol::detail::net_owner*>(state.state)->user, nullptr);

    qcontrol::AcceptResult accepted = qcontrol::AcceptResult::track(Tag{1});
    const qcontrol_net_action_t accepted_state = accepted.native();
    NetRelease accept_held;
    accept_held.state = accepted_state.state;
    EXPECT_EQ(accepted_state.type, QCONTROL_NET_ACTION_STATE);

    qcontrol::ConnectResult opened = qcontrol::ConnectResult::session(qcontrol::NetSession::build());
    const qcontrol_net_action_t session = opened.native();
    NetRelease session_held;
    session_held.state = session.session.state;
    EXPECT_EQ(session.type, QCONTROL_NET_ACTION_SESSION);
    EXPECT_EQ(session.session.set_addr, nullptr);
    EXPECT_EQ(session.session.set_port, 0);
    EXPECT_EQ(session.session.inspection_mode, QCONTROL_NET_INSPECTION_DEFAULT);
    EXPECT_EQ(session.session.send_config, nullptr);
    EXPECT_EQ(session.session.recv_config, nullptr);
}

TEST(NetActions, SessionKeepsAddressAndRejectsNul) {
    std::string addr = "10.0.0.1";
    qcontrol::ConnectResult result = qcontrol::ConnectResult::session(
        qcontrol::NetSession::build()
            .set_addr(addr)
            .set_port(443)
            .inspection(qcontrol::InspectionMode::tunnel)
            .send(qcontrol::NetRwConfig{}.prefix("S")));
    addr[0] = 'X';
    const qcontrol_net_action_t action = result.native();
    NetRelease held;
    held.state = action.session.state;
    EXPECT_EQ(action.type, QCONTROL_NET_ACTION_SESSION);
    EXPECT_STREQ(action.session.set_addr, "10.0.0.1");
    EXPECT_EQ(action.session.set_port, 443);
    EXPECT_EQ(action.session.inspection_mode, QCONTROL_NET_INSPECTION_TUNNEL);
    ASSERT_NE(action.session.send_config, nullptr);
    EXPECT_EQ(std::string_view(action.session.send_config->prefix, action.session.send_config->prefix_len), "S");
    EXPECT_EQ(action.session.recv_config, nullptr);

    qcontrol::AcceptResult intercepted = qcontrol::AcceptResult::session(
        qcontrol::NetSession::build().inspection(qcontrol::InspectionMode::intercept));
    const qcontrol_net_action_t intercept = intercepted.native();
    NetRelease intercept_held;
    intercept_held.state = intercept.session.state;
    EXPECT_EQ(intercept.session.inspection_mode, QCONTROL_NET_INSPECTION_INTERCEPT);

    qcontrol::ConnectResult kept =
        qcontrol::ConnectResult::session(qcontrol::NetSession::build().inspection(qcontrol::InspectionMode::keep));
    const qcontrol_net_action_t keep = kept.native();
    NetRelease keep_held;
    keep_held.state = keep.session.state;
    EXPECT_EQ(keep.session.inspection_mode, QCONTROL_NET_INSPECTION_DEFAULT);

    EXPECT_THROW(qcontrol::NetSession::build().set_addr(std::string_view("a\0b", 3)), std::invalid_argument);

    qcontrol::ConnectResult cleared = qcontrol::ConnectResult::session(
        qcontrol::NetSession::build().recv(qcontrol::NetRwConfig{}));
    const qcontrol_net_action_t empty = cleared.native();
    NetRelease empty_held;
    empty_held.state = empty.session.state;
    EXPECT_EQ(empty.session.recv_config, nullptr);
}

TEST(NetActions, TransformOrderIsPrefixReplaceMemberSuffix) {
    NetOrder::seen = 0;
    NetOrder::mid.clear();
    const auto desc = qcontrol::plugin<NetOrder>("net-order").on_net_connect(&NetOrder::connect).descriptor();
    qcontrol_net_connect_event_t event{};
    const qcontrol_net_action_t action = desc.on_net_connect(&event);
    NetRelease held;
    held.state = action.session.state;
    ASSERT_EQ(action.type, QCONTROL_NET_ACTION_SESSION);
    ASSERT_NE(action.session.recv_config, nullptr);

    Mem mem;
    mem.bytes = "a";
    qcontrol_buffer_t buffer{&mem, &kOps};
    qcontrol_net_ctx_t ctx{};
    apply_net_order(action.session.recv_config, action.session.state, &ctx, &buffer);
    EXPECT_EQ(NetOrder::seen, 7);
    EXPECT_EQ(NetOrder::mid, "P:b");
    EXPECT_EQ(mem.bytes, "P:b:S");

    NetPlain::calls = 0;
    const auto plain = qcontrol::plugin<NetPlain>("net-plain").on_net_connect(&NetPlain::connect).descriptor();
    const qcontrol_net_action_t plain_action = plain.on_net_connect(&event);
    NetRelease plain_held;
    plain_held.state = plain_action.session.state;
    Mem plain_mem;
    plain_mem.bytes = "z";
    qcontrol_buffer_t plain_buffer{&plain_mem, &kOps};
    ASSERT_NE(plain_action.session.send_config, nullptr);
    const qcontrol_net_action_t transformed =
        plain_action.session.send_config->transform(plain_action.session.state, &ctx, &plain_buffer);
    EXPECT_EQ(transformed.type, QCONTROL_NET_ACTION_PASS);
    EXPECT_EQ(NetPlain::calls, 1);
    EXPECT_EQ(plain_mem.bytes, "z!");
}

TEST(NetActions, DemoRewriteKeepsTheSameLength) {
    const auto desc = qcontrol::plugin<NetRewrite>("net-rewrite").on_net_connect(&NetRewrite::connect).descriptor();
    qcontrol_net_connect_event_t event{};
    const qcontrol_net_action_t action = desc.on_net_connect(&event);
    NetRelease held;
    held.state = action.session.state;
    ASSERT_NE(action.session.recv_config, nullptr);

    const std::string original = "hello from demo server\n";
    Mem mem;
    mem.bytes = original;
    qcontrol_buffer_t buffer{&mem, &kOps};
    qcontrol_net_ctx_t ctx{};
    apply_net_order(action.session.recv_config, action.session.state, &ctx, &buffer);
    EXPECT_EQ(mem.bytes, "hullo from demo client\n");
    EXPECT_EQ(mem.bytes.size(), original.size());
}

namespace {

template <class T>
constexpr bool can_track_http_action() {
    return requires(T value) { qcontrol::HttpAction(qcontrol::track(std::move(value))); };
}

/**
 * Frees an HTTP exchange the test published.
 * `native()` hands the wrapper to the host, so the action destructor leaves
 * it alone. This guard is the host's close.
 */
struct HttpRelease {
    void* state = nullptr;
    ~HttpRelease() { qcontrol::detail::release_http_owner(state); }
};

/**
 * Counts header writes a fake host accepts or rejects.
 * `add` fails and `set` succeeds so the editor's bool follows the host.
 */
struct HeaderCall {
    int adds = 0;
    int sets = 0;
    std::size_t removes = 0;
};

int header_add(void* context, const char*, std::size_t, const char*, std::size_t) {
    ++static_cast<HeaderCall*>(context)->adds;
    return 1;
}

int header_set(void* context, const char*, std::size_t, const char*, std::size_t) {
    ++static_cast<HeaderCall*>(context)->sets;
    return 0;
}

std::size_t header_remove(void* context, const char*, std::size_t) {
    auto* call = static_cast<HeaderCall*>(context);
    call->removes = 2;
    return call->removes;
}

int method_ok(void*, const char*, std::size_t) { return 0; }

void set_status(void* context, std::uint16_t code) { *static_cast<std::uint16_t*>(context) = code; }

}  // namespace

static_assert(!can_track_http_action<int>());

TEST(HttpActions, PassBlockAndBodyMode) {
    const qcontrol_http_action_t passed = qcontrol::HttpRequestAction::pass().native();
    EXPECT_EQ(passed.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(passed.body_mode, QCONTROL_HTTP_BODY_MODE_DEFAULT);
    EXPECT_EQ(passed.state, nullptr);

    const qcontrol_http_action_t blocked =
        qcontrol::HttpRequestAction::block().with_body_mode(qcontrol::BodyMode::buffer).native();
    EXPECT_EQ(blocked.type, QCONTROL_HTTP_ACTION_BLOCK);
    EXPECT_EQ(blocked.body_mode, QCONTROL_HTTP_BODY_MODE_DEFAULT);

    const qcontrol_http_action_t buffered =
        qcontrol::HttpRequestAction::pass().with_body_mode(qcontrol::BodyMode::buffer).native();
    EXPECT_EQ(buffered.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(buffered.body_mode, QCONTROL_HTTP_BODY_MODE_BUFFER);

    const qcontrol_http_action_t later_blocked =
        qcontrol::HttpAction::block().with_body_mode(qcontrol::BodyMode::stream).native();
    EXPECT_EQ(later_blocked.type, QCONTROL_HTTP_ACTION_BLOCK);
    EXPECT_EQ(later_blocked.body_mode, QCONTROL_HTTP_BODY_MODE_DEFAULT);
    EXPECT_EQ(later_blocked.state, nullptr);

    const qcontrol_http_action_t later_buffered =
        qcontrol::HttpAction::pass().with_body_mode(qcontrol::BodyMode::buffer).native();
    EXPECT_EQ(later_buffered.type, QCONTROL_HTTP_ACTION_PASS);
    EXPECT_EQ(later_buffered.body_mode, QCONTROL_HTTP_BODY_MODE_BUFFER);
    EXPECT_EQ(later_buffered.state, nullptr);
}

TEST(HttpActions, TrackKeepsStateThroughBodyMode) {
    qcontrol::HttpRequestAction tracked = qcontrol::HttpRequestAction::track(Tag{4});
    qcontrol::HttpRequestAction streamed = std::move(tracked).with_body_mode(qcontrol::BodyMode::stream);
    const qcontrol_http_action_t state = streamed.native();
    HttpRelease held;
    held.state = state.state;
    EXPECT_EQ(state.type, QCONTROL_HTTP_ACTION_STATE);
    EXPECT_EQ(state.body_mode, QCONTROL_HTTP_BODY_MODE_STREAM);
    ASSERT_NE(state.state, nullptr);
    EXPECT_NE(static_cast<qcontrol::detail::http_owner*>(state.state)->user, nullptr);

    qcontrol::HttpRequestAction plain = qcontrol::HttpRequestAction::track(Tag{5});
    const qcontrol_http_action_t kept = plain.native();
    HttpRelease kept_held;
    kept_held.state = kept.state;
    EXPECT_EQ(kept.type, QCONTROL_HTTP_ACTION_STATE);
    EXPECT_EQ(kept.body_mode, QCONTROL_HTTP_BODY_MODE_DEFAULT);
    EXPECT_NE(static_cast<qcontrol::detail::http_owner*>(kept.state)->user, nullptr);
}

TEST(HttpActions, HeaderEditsReportHostRejection) {
    qcontrol_http_headers_t missing{};
    qcontrol::HeaderEditor rejected{&missing};
    EXPECT_FALSE(rejected.add("a", "b"));
    EXPECT_FALSE(rejected.set(std::span<const std::byte>{}, std::span<const std::byte>{}));
    EXPECT_EQ(rejected.remove("a"), 0u);

    HeaderCall call;
    const qcontrol_http_headers_ops_t ops = {nullptr, nullptr, header_add, header_set, header_remove};
    qcontrol_http_headers_t headers{&call, &ops};
    qcontrol::HeaderEditor editor{&headers};
    const std::byte name[] = {std::byte{'n'}};
    const std::byte value[] = {std::byte{'v'}};
    EXPECT_FALSE(editor.add(std::span<const std::byte>{name, 1}, std::span<const std::byte>{value, 1}));
    EXPECT_TRUE(editor.set("n", "v"));
    EXPECT_EQ(editor.remove(std::span<const std::byte>{name, 1}), 2u);
    EXPECT_EQ(call.adds, 1);
    EXPECT_EQ(call.sets, 1);
    EXPECT_EQ(call.removes, 2u);

    qcontrol_http_request_head_t bare{};
    EXPECT_FALSE(qcontrol::RequestHead{&bare}.set_method("GET"));
    qcontrol_http_request_head_ops_t request_ops{};
    request_ops.set_method = method_ok;
    bare.ops = &request_ops;
    EXPECT_FALSE(qcontrol::RequestHead{&bare}.set_path(std::span<const std::byte>{}));
    EXPECT_TRUE(qcontrol::RequestHead{&bare}.set_method("POST"));

    std::uint16_t code = 0;
    qcontrol_http_response_head_t response{};
    EXPECT_FALSE(qcontrol::ResponseHead{&response}.set_status_code(204));
    EXPECT_FALSE(qcontrol::ResponseHead{&response}.set_reason("No Content"));
    qcontrol_http_response_head_ops_t response_ops{};
    response_ops.set_status_code = set_status;
    response.context = &code;
    response.ops = &response_ops;
    EXPECT_TRUE(qcontrol::ResponseHead{&response}.set_status_code(204));
    EXPECT_EQ(code, 204);
}

namespace {

struct StreamRelease {
    void* state = nullptr;
    ~StreamRelease() { qcontrol::detail::release_stream_owner(state); }
};

struct AssignMem {
    std::string bytes;
};

void assign_set(void* context, const char* data, std::size_t len) {
    static_cast<AssignMem*>(context)->bytes.assign(data == nullptr ? "" : std::string(data, len));
}

int sse_set_ok(void*, const char*, std::size_t) { return 0; }

int sse_set_rejected(void*, const char*, std::size_t) { return 1; }

int sse_clear_ok(void*) { return 0; }

int sse_retry_ok(void*, std::uint64_t) { return 0; }

}  // namespace

static_assert(requires(int value) { qcontrol::StreamAction(qcontrol::track(std::move(value))); });

TEST(StreamActions, PassBlockAndTrack) {
    const qcontrol_stream_action_t passed = qcontrol::StreamAction::pass().native();
    EXPECT_EQ(passed.type, QCONTROL_STREAM_ACTION_PASS);
    EXPECT_EQ(passed.state, nullptr);

    const qcontrol_stream_action_t blocked = qcontrol::StreamAction::block().native();
    EXPECT_EQ(blocked.type, QCONTROL_STREAM_ACTION_BLOCK);
    EXPECT_EQ(blocked.state, nullptr);

    qcontrol::StreamAction tracked = qcontrol::StreamAction::track(Tag{6});
    const qcontrol_stream_action_t state = tracked.native();
    StreamRelease held;
    held.state = state.state;
    EXPECT_EQ(state.type, QCONTROL_STREAM_ACTION_STATE);
    ASSERT_NE(state.state, nullptr);
    EXPECT_NE(static_cast<qcontrol::detail::stream_owner*>(state.state)->user, nullptr);
}

TEST(StreamActions, AssignAndSseSettersFollowTheHost) {
    AssignMem mem;
    qcontrol_buffer_ops_t ops{};
    ops.set = assign_set;
    qcontrol_buffer_t buffer{&mem, &ops};
    qcontrol_websocket_message_event_t message{};
    message.body = &buffer;
    const std::byte bytes[] = {std::byte{'p'}, std::byte{'i'}, std::byte{'n'}, std::byte{'g'}};
    EXPECT_TRUE(qcontrol::WebSocketMessageEvent(&message).assign(std::span<const std::byte>{bytes, 4}));
    EXPECT_EQ(mem.bytes, "ping");
    EXPECT_TRUE(qcontrol::WebSocketMessageEvent(&message).assign("pong"));
    EXPECT_EQ(mem.bytes, "pong");

    qcontrol_sse_event_ops_t sse_ops{};
    sse_ops.set_event_name = sse_set_ok;
    sse_ops.set_id = sse_set_rejected;
    sse_ops.clear_event_name = sse_clear_ok;
    sse_ops.set_retry_ms = sse_retry_ok;
    qcontrol_sse_event_t handle{nullptr, &sse_ops};
    qcontrol_sse_event_record_t record{};
    record.event_handle = &handle;
    qcontrol::SseEvent event(&record);
    EXPECT_TRUE(event.can_mutate());
    EXPECT_TRUE(event.set_event_name("status"));
    EXPECT_FALSE(event.set_id(std::span<const std::byte>{bytes, 1}));
    EXPECT_TRUE(event.clear_event_name());
    EXPECT_TRUE(event.set_retry(1500));
    EXPECT_FALSE(event.clear_retry());
    EXPECT_FALSE(event.set_data("pong"));
}

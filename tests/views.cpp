/**
 * @file tests/views.cpp
 * @brief Borrowed-view checks for host lengths and process identity.
 *
 * The tests build a host record in memory and read it back through the C++
 * view. Path bytes are taken at the host length. File cases cover open, read,
 * write, close, path operations, and the transform context. Exec cases cover
 * the spawn record, the child streams, and the transform context. Net cases
 * cover connect, accept, the later events, and the transform context. HTTP
 * cases cover the request and response records, body chunks, and the exchange.
 * WebSocket and SSE cases cover the stream context and the host lengths.
 */

#include <qcontrol/exec.hpp>
#include <qcontrol/file.hpp>
#include <qcontrol/http.hpp>
#include <qcontrol/net.hpp>
#include <qcontrol/process.hpp>
#include <qcontrol/sse.hpp>
#include <qcontrol/websocket.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

TEST(ProcessView, PathUsesTheHostLength) {
    char self_bytes[] = {'s', 'e', 'l', 'f', 'Z'};
    qcontrol_process_identity_t identity{};
    identity.pid = 9;
    identity.exec_path = self_bytes;
    identity.exec_path_len = 4;

    const qcontrol::ProcessIdentity view(&identity);
    EXPECT_EQ(view.pid(), 9);
    EXPECT_EQ(view.exec_path(), std::string_view("self"));
    EXPECT_EQ(view.exec_path().size(), 4u);
    EXPECT_EQ(self_bytes[4], 'Z');

    identity.exec_path = nullptr;
    identity.exec_path_len = 4;
    EXPECT_TRUE(qcontrol::ProcessIdentity(&identity).exec_path().empty());

    identity.exec_path = self_bytes;
    identity.exec_path_len = 0;
    EXPECT_TRUE(qcontrol::ProcessIdentity(&identity).exec_path().empty());

    const qcontrol::ProcessIdentity missing(nullptr);
    EXPECT_EQ(missing.pid(), 0);
    EXPECT_TRUE(missing.exec_path().empty());
    EXPECT_TRUE(missing.lineage().empty());
}

TEST(ProcessView, LineageIsNearestAncestorFirst) {
    char near_bytes[] = {'n', 'e', 'a', 'r', 'Q'};
    char far_bytes[] = {'f', 'a', 'r'};
    qcontrol_process_lineage_entry_t entries[2]{};
    entries[0].pid = 20;
    entries[0].exec_path = near_bytes;
    entries[0].exec_path_len = 4;
    entries[1].pid = 7;
    entries[1].exec_path = far_bytes;
    entries[1].exec_path_len = 3;

    qcontrol_process_identity_t identity{};
    identity.pid = 3;
    identity.lineage = entries;
    identity.lineage_len = 2;

    const qcontrol::ProcessIdentity view(&identity);
    const qcontrol::ProcessIdentity copied = view;
    const auto lineage = copied.lineage();
    ASSERT_EQ(lineage.size(), 2u);
    EXPECT_EQ(lineage[0].pid(), 20);
    EXPECT_EQ(lineage[0].exec_path(), std::string_view("near"));
    EXPECT_EQ(near_bytes[4], 'Q');
    EXPECT_EQ(lineage[1].pid(), 7);
    EXPECT_EQ(lineage[1].exec_path(), std::string_view("far"));
    EXPECT_EQ(lineage[0].exec_path().data(), near_bytes);
}

TEST(ProcessView, PidSaturatesToInt32) {
    constexpr auto hi = std::numeric_limits<std::int32_t>::max();
    constexpr auto lo = std::numeric_limits<std::int32_t>::min();
    EXPECT_EQ(qcontrol::detail::saturate_i32(42), 42);
    EXPECT_EQ(qcontrol::detail::saturate_i32(static_cast<std::int64_t>(hi) + 5), hi);
    EXPECT_EQ(qcontrol::detail::saturate_i32(static_cast<std::int64_t>(lo) - 5), lo);

    qcontrol_process_identity_t identity{};
    identity.pid = static_cast<pid_t>(15);
    EXPECT_EQ(qcontrol::ProcessIdentity(&identity).pid(), 15);
}

TEST(FileView, OpenPathHonorsLengthAndFailure) {
    char path[] = {'/', 't', 'm', 'p', 'Z'};
    qcontrol_file_open_event_t event{};
    event.path = path;
    event.path_len = 4;
    event.flags = 7;
    event.mode = 0644;
    event.result = -13;

    const qcontrol::FileOpenEvent failed(&event);
    EXPECT_EQ(failed.path(), std::string_view("/tmp"));
    EXPECT_EQ(failed.path().size(), 4u);
    EXPECT_EQ(path[4], 'Z');
    ASSERT_TRUE(failed.path_utf8().has_value());
    EXPECT_EQ(*failed.path_utf8(), std::string_view("/tmp"));
    EXPECT_EQ(failed.flags(), 7);
    EXPECT_EQ(failed.mode(), 0644u);
    EXPECT_EQ(failed.result(), -13);
    EXPECT_FALSE(failed.succeeded());
    EXPECT_FALSE(failed.fd().has_value());

    event.result = 0;
    const qcontrol::FileOpenEvent opened(&event);
    EXPECT_TRUE(opened.succeeded());
    ASSERT_TRUE(opened.fd().has_value());
    EXPECT_EQ(*opened.fd(), 0);

    path[0] = static_cast<char>(0xFF);
    event.path_len = 1;
    event.result = 3;
    const qcontrol::FileOpenEvent bad(&event);
    EXPECT_EQ(bad.path().size(), 1u);
    EXPECT_EQ(static_cast<unsigned char>(bad.path()[0]), 0xFFu);
    EXPECT_FALSE(bad.path_utf8().has_value());
}

TEST(FileView, ReadAndWriteDataFollowTheHostCounts) {
    char raw[] = {'a', 'b', 'c', 'd'};
    qcontrol_file_read_event_t read{};
    read.fd = 4;
    read.buf = raw;
    read.count = 4;
    read.result = -1;
    const qcontrol::FileReadEvent failed(&read);
    EXPECT_EQ(failed.fd(), 4);
    EXPECT_EQ(failed.count(), 4u);
    EXPECT_EQ(failed.result(), -1);
    EXPECT_TRUE(failed.data().empty());

    read.result = 2;
    const qcontrol::FileReadEvent ok(&read);
    ASSERT_EQ(ok.data().size(), 2u);
    EXPECT_EQ(ok.data()[0], std::byte{'a'});
    EXPECT_EQ(ok.data()[1], std::byte{'b'});

    qcontrol_file_write_event_t write{};
    write.fd = 5;
    write.buf = raw;
    write.count = 4;
    write.result = -13;
    const qcontrol::FileWriteEvent asked(&write);
    EXPECT_EQ(asked.fd(), 5);
    EXPECT_EQ(asked.count(), 4u);
    EXPECT_EQ(asked.result(), -13);
    ASSERT_EQ(asked.data().size(), 4u);
    EXPECT_EQ(asked.data()[3], std::byte{'d'});
}

TEST(FileView, CloseSucceedsOnlyOnZero) {
    qcontrol_file_close_event_t event{};
    event.fd = 8;
    event.result = -1;
    const qcontrol::FileCloseEvent failed(&event);
    EXPECT_EQ(failed.fd(), 8);
    EXPECT_EQ(failed.result(), -1);
    EXPECT_FALSE(failed.succeeded());

    event.result = 0;
    EXPECT_TRUE(qcontrol::FileCloseEvent(&event).succeeded());
}

TEST(FileView, PathOpViewsAndContext) {
    char primary[] = {'o', 'n', 'e', 'X'};
    qcontrol_file_op_event_t event{};
    event.kind = QCONTROL_FILE_OP_RENAME;
    event.policy_class = QCONTROL_FILE_POLICY_CLASS_WRITE;
    event.path = primary;
    event.path_len = 3;
    event.secondary_path = nullptr;
    event.secondary_path_len = 0;
    event.dirfd = -1;
    event.secondary_dirfd = -1;
    event.at_flags = 17;
    event.result = 0;

    const qcontrol::FileOpEvent one(&event);
    EXPECT_EQ(one.kind(), qcontrol::FileOpKind::rename);
    EXPECT_EQ(one.policy_class(), qcontrol::FilePolicyClass::write);
    EXPECT_EQ(one.at_flags(), 17);
    EXPECT_EQ(one.path(), std::string_view("one"));
    EXPECT_TRUE(one.secondary_path().empty());
    ASSERT_TRUE(one.secondary_path_utf8().has_value());
    EXPECT_TRUE(one.secondary_path_utf8()->empty());
    EXPECT_EQ(one.dirfd(), -1);
    EXPECT_EQ(one.secondary_dirfd(), -1);
    EXPECT_TRUE(one.succeeded());

    char secondary[] = {'t', 'w', 'o', static_cast<char>(0xFF)};
    event.secondary_path = secondary;
    event.secondary_path_len = 4;
    event.dirfd = 3;
    event.secondary_dirfd = 9;
    event.result = -2;
    const qcontrol::FileOpEvent two(&event);
    EXPECT_EQ(two.secondary_path().size(), 4u);
    EXPECT_FALSE(two.secondary_path_utf8().has_value());
    EXPECT_EQ(two.path_utf8().has_value(), true);
    EXPECT_EQ(two.dirfd(), 3);
    EXPECT_EQ(two.secondary_dirfd(), 9);
    EXPECT_FALSE(two.succeeded());

    qcontrol_file_ctx_t ctx{};
    ctx.fd = 6;
    ctx.path = nullptr;
    ctx.path_len = 0;
    ctx.flags = 2;
    const qcontrol::FileContext missing(&ctx);
    EXPECT_EQ(missing.fd(), 6);
    EXPECT_TRUE(missing.path().empty());
    ASSERT_TRUE(missing.path_utf8().has_value());
    EXPECT_TRUE(missing.path_utf8()->empty());
    EXPECT_EQ(missing.flags(), 2);

    ctx.path = primary;
    ctx.path_len = 3;
    const qcontrol::FileContext present(&ctx);
    EXPECT_EQ(present.path(), std::string_view("one"));
    ASSERT_TRUE(present.path_utf8().has_value());
    EXPECT_EQ(*present.path_utf8(), std::string_view("one"));

    const qcontrol_file_op_kind_t raw_kinds[] = {
        QCONTROL_FILE_OP_ACCESS, QCONTROL_FILE_OP_STAT,     QCONTROL_FILE_OP_READLINK, QCONTROL_FILE_OP_OPENDIR,
        QCONTROL_FILE_OP_RENAME, QCONTROL_FILE_OP_UNLINK,   QCONTROL_FILE_OP_MKDIR,    QCONTROL_FILE_OP_RMDIR,
        QCONTROL_FILE_OP_LINK,   QCONTROL_FILE_OP_SYMLINK,  QCONTROL_FILE_OP_CHMOD,    QCONTROL_FILE_OP_CHOWN,
    };
    const qcontrol::FileOpKind cpp_kinds[] = {
        qcontrol::FileOpKind::access, qcontrol::FileOpKind::stat,    qcontrol::FileOpKind::readlink,
        qcontrol::FileOpKind::opendir, qcontrol::FileOpKind::rename, qcontrol::FileOpKind::unlink,
        qcontrol::FileOpKind::mkdir,  qcontrol::FileOpKind::rmdir,   qcontrol::FileOpKind::link,
        qcontrol::FileOpKind::symlink, qcontrol::FileOpKind::chmod,  qcontrol::FileOpKind::chown,
    };
    for (int i = 0; i < 12; ++i) {
        event.kind = raw_kinds[i];
        EXPECT_EQ(qcontrol::FileOpEvent(&event).kind(), cpp_kinds[i]);
    }
    event.policy_class = QCONTROL_FILE_POLICY_CLASS_READ;
    EXPECT_EQ(qcontrol::FileOpEvent(&event).policy_class(), qcontrol::FilePolicyClass::read);
}

TEST(ExecView, HostLengthsAndAbsentCwd) {
    char path[] = {'/', 'b', 'i', 'n', 'Z'};
    char arg0[] = {'e', 'c', 'h', 'o', '\0', 'N', 'O'};
    char arg1[] = {'h', 'i', '\0'};
    char hidden[] = {'n', 'o', 'p', 'e', '\0'};
    const char* argv[] = {arg0, arg1, hidden};
    char env0[] = {'A', '=', '1', '\0', 'Z'};
    const char* envp[] = {env0, hidden};

    qcontrol_exec_event_t event{};
    event.path = path;
    event.path_len = 4;
    event.argv = argv;
    event.argc = 2;
    event.envp = envp;
    event.envc = 1;
    event.cwd = nullptr;
    event.cwd_len = 0;

    const qcontrol::ExecEvent absent(&event);
    EXPECT_EQ(absent.path(), std::string_view("/bin"));
    EXPECT_EQ(path[4], 'Z');
    ASSERT_TRUE(absent.path_utf8().has_value());
    EXPECT_EQ(*absent.path_utf8(), std::string_view("/bin"));
    EXPECT_EQ(absent.argc(), 2u);
    ASSERT_EQ(absent.argv().size(), 2u);
    EXPECT_EQ(absent.argv()[0], std::string_view("echo"));
    EXPECT_EQ(absent.argv()[1], std::string_view("hi"));
    EXPECT_EQ(absent.envc(), 1u);
    EXPECT_EQ(absent.envp()[0], std::string_view("A=1"));
    EXPECT_TRUE(absent.cwd().empty());
    ASSERT_TRUE(absent.cwd_utf8().has_value());
    EXPECT_TRUE(absent.cwd_utf8()->empty());

    char cwd[] = {'/', 't', 'm', 'p', static_cast<char>(0xFF)};
    event.cwd = cwd;
    event.cwd_len = 5;
    path[0] = static_cast<char>(0xFF);
    event.path_len = 1;
    const qcontrol::ExecEvent bad(&event);
    EXPECT_EQ(bad.path().size(), 1u);
    EXPECT_EQ(static_cast<unsigned char>(bad.path()[0]), 0xFFu);
    EXPECT_FALSE(bad.path_utf8().has_value());
    EXPECT_EQ(bad.cwd().size(), 5u);
    EXPECT_FALSE(bad.cwd_utf8().has_value());
}

TEST(ExecView, StreamsAndContext) {
    char raw[] = {'a', 'b', 'c', 'd'};
    qcontrol_exec_stdin_event_t in{};
    in.pid = 4;
    in.buf = raw;
    in.count = 4;
    const qcontrol::StdinEvent stdin_event(&in);
    EXPECT_EQ(stdin_event.pid(), 4);
    EXPECT_EQ(stdin_event.count(), 4u);
    ASSERT_EQ(stdin_event.data().size(), 4u);
    EXPECT_EQ(stdin_event.data()[0], std::byte{'a'});

    qcontrol_exec_stdout_event_t out{};
    out.pid = 4;
    out.buf = raw;
    out.count = 4;
    out.result = -1;
    const qcontrol::StdoutEvent failed(&out);
    EXPECT_EQ(failed.count(), 4u);
    EXPECT_EQ(failed.result(), -1);
    EXPECT_TRUE(failed.data().empty());
    out.result = 2;
    const qcontrol::StdoutEvent ok(&out);
    ASSERT_EQ(ok.data().size(), 2u);
    EXPECT_EQ(ok.data()[1], std::byte{'b'});

    qcontrol_exec_stderr_event_t err{};
    err.pid = 8;
    err.buf = raw;
    err.count = 4;
    err.result = -13;
    EXPECT_TRUE(qcontrol::StderrEvent(&err).data().empty());
    EXPECT_EQ(qcontrol::StderrEvent(&err).result(), -13);
    err.result = 4;
    EXPECT_EQ(qcontrol::StderrEvent(&err).data().size(), 4u);
    EXPECT_EQ(qcontrol::StderrEvent(&err).pid(), 8);

    qcontrol_exec_exit_event_t exited{};
    exited.pid = 9;
    exited.exit_code = 3;
    exited.exit_signal = 0;
    const qcontrol::ExitEvent normal(&exited);
    EXPECT_TRUE(normal.exited_normally());
    EXPECT_EQ(normal.exit_code(), 3);
    EXPECT_EQ(normal.exit_signal(), 0);
    EXPECT_EQ(normal.pid(), 9);
    exited.exit_signal = 15;
    const qcontrol::ExitEvent signaled(&exited);
    EXPECT_FALSE(signaled.exited_normally());
    EXPECT_EQ(signaled.exit_signal(), 15);

    char path[] = {'/', 'b', '\0'};
    const char* argv[] = {path};
    qcontrol_exec_ctx_t ctx{};
    ctx.pid = 9;
    ctx.path = path;
    ctx.path_len = 2;
    ctx.argv = argv;
    ctx.argc = 1;
    const qcontrol::ExecContext view(&ctx);
    EXPECT_EQ(view.pid(), 9);
    EXPECT_EQ(view.path(), std::string_view("/b"));
    ASSERT_TRUE(view.path_utf8().has_value());
    EXPECT_EQ(view.argc(), 1u);
    EXPECT_EQ(view.argv()[0], std::string_view("/b"));
}

TEST(NetView, AddressesPortsAndProcessUseTheHostRecord) {
    char dst[] = {'1', '0', '.', '0', '.', '0', '.', '1', 'Z'};
    char src[] = {'1', '0', '.', '1', 'Z'};
    char path[] = {'a', 'p', 'p', 'Z'};
    qcontrol_net_connect_event_t connect{};
    connect.fd = 7;
    connect.dst_addr = dst;
    connect.dst_addr_len = 8;
    connect.dst_port = 443;
    connect.src_addr = src;
    connect.src_addr_len = 4;
    connect.src_port = 9;
    connect.result = 0;
    connect.process.pid = 42;
    connect.process.exec_path = path;
    connect.process.exec_path_len = 3;

    const qcontrol::ConnectEvent outbound(&connect);
    EXPECT_EQ(outbound.fd(), 7);
    EXPECT_EQ(outbound.dst_addr(), std::string_view("10.0.0.1"));
    EXPECT_EQ(dst[8], 'Z');
    EXPECT_EQ(outbound.dst_port(), 443);
    EXPECT_EQ(outbound.src_addr(), std::string_view("10.1"));
    EXPECT_EQ(outbound.src_port(), 9);
    EXPECT_EQ(outbound.result(), 0);
    EXPECT_TRUE(outbound.succeeded());
    EXPECT_EQ(outbound.process().pid(), 42);
    EXPECT_EQ(outbound.process().exec_path(), std::string_view("app"));

    connect.result = -13;
    connect.src_addr = nullptr;
    connect.src_addr_len = 0;
    const qcontrol::ConnectEvent failed(&connect);
    EXPECT_FALSE(failed.succeeded());
    EXPECT_EQ(failed.result(), -13);
    EXPECT_TRUE(failed.src_addr().empty());

    qcontrol_net_accept_event_t accept{};
    accept.fd = 0;
    accept.listen_fd = 3;
    accept.src_addr = src;
    accept.src_addr_len = 4;
    accept.src_port = 40000;
    accept.dst_addr = dst;
    accept.dst_addr_len = 8;
    accept.dst_port = 80;
    accept.result = 0;
    const qcontrol::AcceptEvent accepted(&accept);
    EXPECT_TRUE(accepted.succeeded());
    EXPECT_EQ(accepted.fd(), 0);
    EXPECT_EQ(accepted.listen_fd(), 3);
    EXPECT_EQ(accepted.src_addr(), std::string_view("10.1"));
    EXPECT_EQ(accepted.src_port(), 40000);
    EXPECT_EQ(accepted.dst_addr(), std::string_view("10.0.0.1"));
    EXPECT_EQ(accepted.dst_port(), 80);
    accept.result = -1;
    EXPECT_FALSE(qcontrol::AcceptEvent(&accept).succeeded());
}

TEST(NetView, LaterEventsAndContext) {
    char version[] = {'T', 'L', 'S', 'v', '1', '.', '3', 'Z'};
    qcontrol_net_tls_event_t tls{};
    tls.fd = 4;
    tls.version = version;
    tls.version_len = 7;
    tls.cipher = nullptr;
    tls.cipher_len = 0;
    const qcontrol::TlsEvent handshake(&tls);
    EXPECT_EQ(handshake.fd(), 4);
    EXPECT_EQ(handshake.version(), std::string_view("TLSv1.3"));
    EXPECT_TRUE(handshake.cipher().empty());
    char cipher[] = {'A', 'E', 'S', 'Z'};
    tls.cipher = cipher;
    tls.cipher_len = 3;
    EXPECT_EQ(qcontrol::TlsEvent(&tls).cipher(), std::string_view("AES"));

    char domain[] = {'e', 'x', 'a', 'm', 'p', 'l', 'e', 'Z'};
    qcontrol_net_domain_event_t named{};
    named.fd = 4;
    named.domain = domain;
    named.domain_len = 7;
    EXPECT_EQ(qcontrol::DomainEvent(&named).domain(), std::string_view("example"));

    char protocol[] = {'h', '2', 'Z'};
    qcontrol_net_protocol_event_t proto{};
    proto.fd = 4;
    proto.protocol = protocol;
    proto.protocol_len = 2;
    EXPECT_EQ(qcontrol::ProtocolEvent(&proto).protocol(), std::string_view("h2"));

    char raw[] = {'a', 'b', 'c', 'd'};
    qcontrol_net_send_event_t send{};
    send.fd = 4;
    send.buf = raw;
    send.count = 3;
    const qcontrol::SendEvent sending(&send);
    EXPECT_EQ(sending.fd(), 4);
    EXPECT_EQ(sending.count(), 3u);
    ASSERT_EQ(sending.data().size(), 3u);
    EXPECT_EQ(sending.data()[2], std::byte{'c'});

    qcontrol_net_recv_event_t recv{};
    recv.fd = 4;
    recv.buf = raw;
    recv.count = 4;
    recv.result = -1;
    EXPECT_TRUE(qcontrol::RecvEvent(&recv).data().empty());
    EXPECT_EQ(qcontrol::RecvEvent(&recv).result(), -1);
    recv.result = 2;
    ASSERT_EQ(qcontrol::RecvEvent(&recv).data().size(), 2u);
    EXPECT_EQ(qcontrol::RecvEvent(&recv).data()[1], std::byte{'b'});

    qcontrol_net_close_event_t closed{};
    closed.fd = 4;
    closed.result = 0;
    EXPECT_TRUE(qcontrol::CloseEvent(&closed).succeeded());
    closed.result = -9;
    EXPECT_FALSE(qcontrol::CloseEvent(&closed).succeeded());
    EXPECT_EQ(qcontrol::CloseEvent(&closed).result(), -9);

    char peer[] = {'1', '0', '.', '2', 'Z'};
    qcontrol_net_ctx_t ctx{};
    ctx.fd = 4;
    ctx.direction = QCONTROL_NET_INBOUND;
    ctx.dst_addr = peer;
    ctx.dst_addr_len = 4;
    ctx.src_port = 1;
    ctx.dst_port = 2;
    ctx.is_tls = 0;
    ctx.domain = nullptr;
    ctx.domain_len = 0;
    ctx.protocol = protocol;
    ctx.protocol_len = 2;
    ctx.process.pid = 8;
    const qcontrol::NetContext inbound(&ctx);
    EXPECT_EQ(inbound.fd(), 4);
    EXPECT_EQ(inbound.direction(), qcontrol::NetDirection::inbound);
    EXPECT_FALSE(inbound.tls());
    EXPECT_TRUE(inbound.domain().empty());
    EXPECT_TRUE(inbound.tls_version().empty());
    EXPECT_TRUE(inbound.tls_cipher().empty());
    EXPECT_EQ(inbound.protocol(), std::string_view("h2"));
    EXPECT_EQ(inbound.dst_addr(), std::string_view("10.2"));
    EXPECT_EQ(peer[4], 'Z');
    EXPECT_EQ(inbound.src_port(), 1);
    EXPECT_EQ(inbound.dst_port(), 2);
    EXPECT_EQ(inbound.process().pid(), 8);

    ctx.direction = QCONTROL_NET_OUTBOUND;
    ctx.is_tls = 1;
    ctx.tls_version = version;
    ctx.tls_version_len = 7;
    ctx.tls_cipher = cipher;
    ctx.tls_cipher_len = 3;
    const qcontrol::NetContext outbound(&ctx);
    EXPECT_EQ(outbound.direction(), qcontrol::NetDirection::outbound);
    EXPECT_TRUE(outbound.tls());
    EXPECT_EQ(outbound.tls_version(), std::string_view("TLSv1.3"));
    EXPECT_EQ(outbound.tls_cipher(), std::string_view("AES"));
}

namespace {

/**
 * Request-head bytes a fake host returns through the ops table.
 * The lengths are shorter than the arrays so a view that calls strlen would
 * include the trailing marker.
 */
struct HeadText {
    const char* raw = nullptr;
    std::size_t raw_len = 0;
    const char* method = nullptr;
    std::size_t method_len = 0;
    const char* scheme = nullptr;
    std::size_t scheme_len = 0;
    const char* authority = nullptr;
    std::size_t authority_len = 0;
    const char* path = nullptr;
    std::size_t path_len = 0;
    const qcontrol_http_header_t* original = nullptr;
    std::size_t original_count = 0;
};

const char* head_raw(void* context) { return static_cast<HeadText*>(context)->raw; }
std::size_t head_raw_len(void* context) { return static_cast<HeadText*>(context)->raw_len; }
const char* head_method(void* context) { return static_cast<HeadText*>(context)->method; }
std::size_t head_method_len(void* context) { return static_cast<HeadText*>(context)->method_len; }
const char* head_scheme(void* context) { return static_cast<HeadText*>(context)->scheme; }
std::size_t head_scheme_len(void* context) { return static_cast<HeadText*>(context)->scheme_len; }
const char* head_authority(void* context) { return static_cast<HeadText*>(context)->authority; }
std::size_t head_authority_len(void* context) { return static_cast<HeadText*>(context)->authority_len; }
const char* head_path(void* context) { return static_cast<HeadText*>(context)->path; }
std::size_t head_path_len(void* context) { return static_cast<HeadText*>(context)->path_len; }

const qcontrol_http_header_t* head_original(void* context, std::size_t* count) {
    auto* text = static_cast<HeadText*>(context);
    *count = text->original_count;
    return text->original;
}

/** Response-head bytes for the same length check. */
struct StatusText {
    std::uint16_t code = 0;
    const char* reason = nullptr;
    std::size_t reason_len = 0;
};

std::uint16_t status_code(void* context) { return static_cast<StatusText*>(context)->code; }
const char* status_reason(void* context) { return static_cast<StatusText*>(context)->reason; }
std::size_t status_reason_len(void* context) { return static_cast<StatusText*>(context)->reason_len; }

}  // namespace

static_assert(static_cast<int>(qcontrol::WebSocketMessageKind::text) == QCONTROL_WEBSOCKET_MESSAGE_TEXT);
static_assert(static_cast<int>(qcontrol::WebSocketMessageKind::binary) == QCONTROL_WEBSOCKET_MESSAGE_BINARY);

TEST(HttpView, LengthsFlagsAndContext) {
    char raw[] = {'/', 'a', 'Z'};
    char method[] = {'G', 'E', 'T', 'Z'};
    char authority[] = {'h', 'o', 's', 't', 'Z'};
    char path[] = {'/', 'a', 'Z'};
    char name[] = {'H', 'o', 's', 't', 'Z'};
    char value[] = {'a', '.', 'b', 'Z'};
    char typed_name[] = {'C', 'o', 'n', 't', 'e', 'n', 't', '-', 'T', 'y', 'p', 'e'};
    char typed_value[] = {'t', 'e', 'x', 't'};
    qcontrol_http_header_t headers[2]{};
    headers[0].name = name;
    headers[0].name_len = 4;
    headers[0].value = value;
    headers[0].value_len = 3;
    headers[1].name = typed_name;
    headers[1].name_len = sizeof typed_name;
    headers[1].value = typed_value;
    headers[1].value_len = sizeof typed_value;

    HeadText head_text;
    head_text.raw = raw;
    head_text.raw_len = 2;
    head_text.method = method;
    head_text.method_len = 3;
    head_text.scheme = nullptr;
    head_text.scheme_len = 0;
    head_text.authority = authority;
    head_text.authority_len = 4;
    head_text.path = path;
    head_text.path_len = 2;
    qcontrol_http_request_head_ops_t head_ops{};
    head_ops.raw_target = head_raw;
    head_ops.raw_target_len = head_raw_len;
    head_ops.method = head_method;
    head_ops.method_len = head_method_len;
    head_ops.scheme = head_scheme;
    head_ops.scheme_len = head_scheme_len;
    head_ops.authority = head_authority;
    head_ops.authority_len = head_authority_len;
    head_ops.path = head_path;
    head_ops.path_len = head_path_len;
    head_ops.original_headers = head_original;
    qcontrol_http_request_head_t head{};
    head.context = &head_text;
    head.ops = &head_ops;

    qcontrol_http_request_event_t request{};
    request.ctx.exchange_id = 11;
    request.ctx.version = QCONTROL_HTTP_VERSION_1_1;
    request.ctx.stream_id = 7;
    request.ctx.net.fd = 5;
    request.raw_target = raw;
    request.raw_target_len = 2;
    request.method = method;
    request.method_len = 3;
    request.scheme = nullptr;
    request.scheme_len = 4;
    request.authority = authority;
    request.authority_len = 4;
    request.path = path;
    request.path_len = 2;
    request.headers = headers;
    request.header_count = 2;
    request.head = &head;

    qcontrol::HttpRequestEvent view(&request);
    EXPECT_EQ(view.raw_target(), std::string_view("/a"));
    EXPECT_EQ(raw[2], 'Z');
    EXPECT_EQ(view.method(), std::string_view("GET"));
    EXPECT_EQ(method[3], 'Z');
    EXPECT_FALSE(view.scheme().has_value());
    EXPECT_FALSE(view.scheme_utf8().has_value());
    ASSERT_TRUE(view.authority().has_value());
    EXPECT_EQ(*view.authority(), std::string_view("host"));
    EXPECT_EQ(authority[4], 'Z');
    EXPECT_EQ(view.path(), std::string_view("/a"));
    EXPECT_EQ(view.header_count(), 2u);
    EXPECT_EQ(view.headers().size(), 2u);
    EXPECT_FALSE(view.headers().empty());
    int seen = 0;
    for (const qcontrol::HeaderView header : view.headers()) {
        if (seen == 0) {
            EXPECT_EQ(header.name(), std::string_view("Host"));
            EXPECT_EQ(header.name().size(), 4u);
            EXPECT_EQ(name[4], 'Z');
            ASSERT_TRUE(header.name_utf8().has_value());
            EXPECT_EQ(*header.name_utf8(), std::string_view("Host"));
            EXPECT_EQ(header.value(), std::string_view("a.b"));
            ASSERT_TRUE(header.value_utf8().has_value());
            EXPECT_EQ(*header.value_utf8(), std::string_view("a.b"));
        }
        ++seen;
    }
    EXPECT_EQ(seen, 2);
    const auto looked_up = view.header("content-type");
    ASSERT_TRUE(looked_up.has_value());
    EXPECT_EQ(looked_up->size(), 4u);
    EXPECT_EQ(looked_up->front(), std::byte{'t'});
    EXPECT_FALSE(view.header("missing").has_value());
    EXPECT_TRUE(view.original_headers().empty());
    head_text.original = headers;
    head_text.original_count = 1;
    EXPECT_EQ(view.original_headers().size(), 1u);
    head_text.original = nullptr;
    head_text.original_count = 0;

    ASSERT_TRUE(view.head().has_value());
    EXPECT_EQ(view.head()->raw_target(), std::string_view("/a"));
    EXPECT_EQ(view.head()->method(), std::string_view("GET"));
    EXPECT_EQ(view.head()->path(), std::string_view("/a"));
    EXPECT_FALSE(view.head()->scheme().has_value());
    ASSERT_TRUE(view.head()->authority().has_value());
    EXPECT_EQ(*view.head()->authority(), std::string_view("host"));
    ASSERT_TRUE(view.head_mut().has_value());
    ASSERT_TRUE(view.headers_mut().has_value());

    char empty_scheme[] = {'\0'};
    request.scheme = empty_scheme;
    request.scheme_len = 0;
    ASSERT_TRUE(qcontrol::HttpRequestEvent(&request).scheme().has_value());
    EXPECT_TRUE(qcontrol::HttpRequestEvent(&request).scheme()->empty());

    request.head = nullptr;
    EXPECT_FALSE(qcontrol::HttpRequestEvent(&request).head().has_value());
    EXPECT_FALSE(qcontrol::HttpRequestEvent(&request).head_mut().has_value());
    EXPECT_TRUE(qcontrol::HttpRequestEvent(&request).original_headers().empty());

    EXPECT_EQ(view.ctx().exchange_id(), 11u);
    EXPECT_EQ(view.ctx().version(), qcontrol::HttpVersion::http11);
    EXPECT_FALSE(view.ctx().stream_id().has_value());
    EXPECT_EQ(view.ctx().net().fd(), 5);
    request.ctx.version = QCONTROL_HTTP_VERSION_2;
    request.ctx.stream_id = 0;
    ASSERT_TRUE(qcontrol::HttpRequestEvent(&request).ctx().stream_id().has_value());
    EXPECT_EQ(*qcontrol::HttpRequestEvent(&request).ctx().stream_id(), 0u);
    request.ctx.version = QCONTROL_HTTP_VERSION_UNKNOWN;
    EXPECT_EQ(qcontrol::HttpRequestEvent(&request).ctx().version(), qcontrol::HttpVersion::unknown);
    request.ctx.version = QCONTROL_HTTP_VERSION_1_0;
    EXPECT_EQ(qcontrol::HttpRequestEvent(&request).ctx().version(), qcontrol::HttpVersion::http10);

    char bad_path[] = {'\xff'};
    request.path = bad_path;
    request.path_len = 1;
    EXPECT_FALSE(qcontrol::HttpRequestEvent(&request).path_utf8().has_value());
    EXPECT_EQ(qcontrol::HttpRequestEvent(&request).path().size(), 1u);

    char chunk[] = {'{', 'a', 'Z'};
    qcontrol_http_body_event_t body{};
    body.kind = QCONTROL_HTTP_MESSAGE_REQUEST;
    body.bytes = chunk;
    body.bytes_len = 2;
    body.body = nullptr;
    body.offset = 4;
    body.flags = QCONTROL_HTTP_BODY_FLAG_TRANSFER_DECODED | QCONTROL_HTTP_BODY_FLAG_CONTENT_DECODED;
    body.end_of_stream = 1;
    qcontrol::HttpBodyEvent chunk_view(&body);
    EXPECT_EQ(chunk_view.kind(), qcontrol::HttpMessageKind::request);
    ASSERT_EQ(chunk_view.bytes().size(), 2u);
    EXPECT_EQ(chunk_view.bytes()[0], std::byte{'{'});
    EXPECT_EQ(chunk[2], 'Z');
    ASSERT_TRUE(chunk_view.text_utf8().has_value());
    EXPECT_EQ(*chunk_view.text_utf8(), std::string_view("{a"));
    EXPECT_FALSE(chunk_view.body().has_value());
    EXPECT_FALSE(chunk_view.body_mut().has_value());
    EXPECT_EQ(chunk_view.offset(), 4u);
    EXPECT_TRUE(chunk_view.flags().transfer_decoded());
    EXPECT_TRUE(chunk_view.flags().content_decoded());
    EXPECT_TRUE(chunk_view.end_of_stream());
    char bad[] = {'\xff'};
    body.bytes = bad;
    body.bytes_len = 1;
    EXPECT_FALSE(qcontrol::HttpBodyEvent(&body).text_utf8().has_value());

    char reason[] = {'O', 'K', 'Z'};
    StatusText status_text;
    status_text.code = 201;
    status_text.reason = reason;
    status_text.reason_len = 2;
    qcontrol_http_response_head_ops_t status_ops{};
    status_ops.status_code = status_code;
    status_ops.reason = status_reason;
    status_ops.reason_len = status_reason_len;
    qcontrol_http_response_head_t response_head{};
    response_head.context = &status_text;
    response_head.ops = &status_ops;
    qcontrol_http_response_event_t response{};
    response.status_code = 200;
    response.reason = reason;
    response.reason_len = 2;
    response.headers = headers;
    response.header_count = 1;
    response.head = &response_head;
    qcontrol::HttpResponseEvent response_view(&response);
    EXPECT_EQ(response_view.status_code(), 200);
    EXPECT_EQ(response_view.reason(), std::string_view("OK"));
    EXPECT_EQ(reason[2], 'Z');
    EXPECT_EQ(response_view.header_count(), 1u);
    ASSERT_TRUE(response_view.header("HOST").has_value());
    EXPECT_EQ(response_view.header("HOST")->size(), 3u);
    ASSERT_TRUE(response_view.head().has_value());
    EXPECT_EQ(response_view.head()->status_code(), 201);
    EXPECT_EQ(response_view.head()->reason(), std::string_view("OK"));
    ASSERT_TRUE(response_view.head_mut().has_value());
    response.head = nullptr;
    EXPECT_FALSE(qcontrol::HttpResponseEvent(&response).head().has_value());
    EXPECT_FALSE(qcontrol::HttpResponseEvent(&response).headers_mut().has_value());

    qcontrol_http_header_t trailer{};
    trailer.name = name;
    trailer.name_len = 4;
    trailer.value = value;
    trailer.value_len = 3;
    qcontrol_http_trailers_event_t trailers{};
    trailers.kind = QCONTROL_HTTP_MESSAGE_RESPONSE;
    trailers.headers = &trailer;
    trailers.header_count = 1;
    trailers.header_block = nullptr;
    qcontrol::HttpTrailersEvent trailer_view(&trailers);
    EXPECT_EQ(trailer_view.kind(), qcontrol::HttpMessageKind::response);
    EXPECT_EQ(trailer_view.header_count(), 1u);
    EXPECT_EQ((*trailer_view.headers().begin()).name(), std::string_view("Host"));
    EXPECT_FALSE(trailer_view.headers_mut().has_value());

    qcontrol_http_message_done_event_t done{};
    done.kind = QCONTROL_HTTP_MESSAGE_RESPONSE;
    done.body_bytes = 9;
    const qcontrol::HttpMessageDoneEvent done_view(&done);
    EXPECT_EQ(done_view.kind(), qcontrol::HttpMessageKind::response);
    EXPECT_EQ(done_view.body_bytes(), 9u);

    qcontrol_http_exchange_close_event_t closed{};
    closed.reason = QCONTROL_HTTP_CLOSE_ABORTED;
    closed.flags = QCONTROL_HTTP_EXCHANGE_FLAG_REQUEST_DONE | QCONTROL_HTTP_EXCHANGE_FLAG_RESPONSE_DONE;
    const qcontrol::HttpExchangeCloseEvent close_view(&closed);
    EXPECT_EQ(close_view.reason(), qcontrol::HttpCloseReason::aborted);
    EXPECT_TRUE(close_view.flags().request_done());
    EXPECT_TRUE(close_view.flags().response_done());
    closed.reason = static_cast<qcontrol_http_close_reason_t>(99);
    EXPECT_EQ(qcontrol::HttpExchangeCloseEvent(&closed).reason(), qcontrol::HttpCloseReason::complete);
    closed.flags = 0;
    EXPECT_FALSE(qcontrol::HttpExchangeCloseEvent(&closed).flags().request_done());
    EXPECT_FALSE(qcontrol::HttpExchangeCloseEvent(&closed).flags().response_done());
}

TEST(StreamView, WebSocketLengthsAndMutation) {
    char sub[] = {'c', 'h', 'a', 't', 'Z'};
    char ext[] = {'p', 'e', 'r', 'm', 'Z'};
    qcontrol_websocket_open_event_t opened{};
    opened.ctx.connection_id = 3;
    opened.ctx.exchange_id = 8;
    opened.ctx.http_version = QCONTROL_HTTP_VERSION_1_1;
    opened.ctx.protocol = QCONTROL_STREAM_PROTOCOL_WEBSOCKET;
    opened.ctx.net.fd = 6;
    opened.subprotocol = sub;
    opened.subprotocol_len = 4;
    opened.extensions = nullptr;
    opened.extensions_len = 4;
    const qcontrol::WebSocketOpenEvent open_view(&opened);
    EXPECT_EQ(open_view.subprotocol(), std::string_view("chat"));
    EXPECT_EQ(sub[4], 'Z');
    EXPECT_TRUE(open_view.extensions().empty());
    EXPECT_EQ(open_view.ctx().connection_id(), 3u);
    EXPECT_EQ(open_view.ctx().exchange_id(), 8u);
    EXPECT_EQ(open_view.ctx().http_version(), qcontrol::HttpVersion::http11);
    EXPECT_EQ(open_view.ctx().protocol(), qcontrol::StreamProtocol::websocket);
    EXPECT_EQ(open_view.ctx().net().fd(), 6);

    char payload[] = {'p', 'i', 'n', 'g', 'Z'};
    qcontrol_websocket_message_event_t message{};
    message.kind = QCONTROL_WEBSOCKET_MESSAGE_TEXT;
    message.bytes = payload;
    message.bytes_len = 4;
    message.body = nullptr;
    qcontrol::WebSocketMessageEvent text(&message);
    ASSERT_EQ(text.bytes().size(), 4u);
    EXPECT_EQ(text.bytes()[0], std::byte{'p'});
    EXPECT_EQ(payload[4], 'Z');
    ASSERT_TRUE(text.text_utf8().has_value());
    EXPECT_EQ(*text.text_utf8(), std::string_view("ping"));
    EXPECT_FALSE(text.can_mutate());
    EXPECT_FALSE(text.body_mut().has_value());
    EXPECT_FALSE(text.assign("other"));
    EXPECT_FALSE(text.assign(std::span<const std::byte>{}));

    message.kind = QCONTROL_WEBSOCKET_MESSAGE_BINARY;
    EXPECT_FALSE(qcontrol::WebSocketMessageEvent(&message).text_utf8().has_value());
    message.kind = QCONTROL_WEBSOCKET_MESSAGE_TEXT;
    char bad[] = {'\xff'};
    message.bytes = bad;
    message.bytes_len = 1;
    EXPECT_FALSE(qcontrol::WebSocketMessageEvent(&message).text_utf8().has_value());
    message.bytes = payload;
    message.bytes_len = 0;
    ASSERT_TRUE(qcontrol::WebSocketMessageEvent(&message).text_utf8().has_value());
    EXPECT_TRUE(qcontrol::WebSocketMessageEvent(&message).text_utf8()->empty());

    char reason[] = {'b', 'y', 'e', 'Z'};
    qcontrol_websocket_close_event_t closed{};
    closed.direction = QCONTROL_STREAM_CLIENT_TO_SERVER;
    closed.code = 1000;
    closed.reason = reason;
    closed.reason_len = 3;
    closed.clean = 1;
    const qcontrol::WebSocketCloseEvent close_view(&closed);
    EXPECT_EQ(close_view.direction(), qcontrol::StreamDirection::client_to_server);
    EXPECT_EQ(close_view.code(), 1000);
    EXPECT_EQ(close_view.reason(), std::string_view("bye"));
    EXPECT_EQ(reason[3], 'Z');
    EXPECT_TRUE(close_view.clean());
    closed.direction = QCONTROL_STREAM_SERVER_TO_CLIENT;
    EXPECT_EQ(qcontrol::WebSocketCloseEvent(&closed).direction(), qcontrol::StreamDirection::server_to_client);
    closed.direction = QCONTROL_STREAM_DIRECTION_UNKNOWN;
    EXPECT_EQ(qcontrol::WebSocketCloseEvent(&closed).direction(), qcontrol::StreamDirection::unknown);
}

TEST(StreamView, SseLengthsAndRetry) {
    char type[] = {'t', 'e', 'x', 't', '/', 'e', 'v', 'e', 'n', 't', '-', 's', 't', 'r', 'e', 'a', 'm', 'Z'};
    qcontrol_sse_open_event_t opened{};
    opened.ctx.protocol = QCONTROL_STREAM_PROTOCOL_SSE;
    opened.ctx.http_version = QCONTROL_HTTP_VERSION_2;
    opened.content_type = type;
    opened.content_type_len = 17;
    const qcontrol::SseOpenEvent open_view(&opened);
    EXPECT_EQ(open_view.content_type(), std::string_view("text/event-stream"));
    EXPECT_EQ(type[17], 'Z');
    EXPECT_EQ(open_view.ctx().protocol(), qcontrol::StreamProtocol::sse);
    EXPECT_EQ(open_view.ctx().http_version(), qcontrol::HttpVersion::http2);

    char name[] = {'m', 'e', 's', 's', 'a', 'g', 'e', 'Z'};
    char id[] = {'a', 'Z'};
    char data[] = {'p', 'i', 'n', 'g', 'Z'};
    qcontrol_sse_event_record_t record{};
    record.event_name = nullptr;
    record.event_name_len = 3;
    record.id = id;
    record.id_len = 1;
    record.has_retry_ms = 0;
    record.retry_ms = 9;
    record.data = data;
    record.data_len = 4;
    record.event_handle = nullptr;
    qcontrol::SseEvent empty_name(&record);
    EXPECT_TRUE(empty_name.event_name().empty());
    ASSERT_TRUE(empty_name.event_name_utf8().has_value());
    EXPECT_TRUE(empty_name.event_name_utf8()->empty());
    record.id = nullptr;
    record.id_len = 1;
    record.data = nullptr;
    record.data_len = 1;
    EXPECT_TRUE(qcontrol::SseEvent(&record).id().empty());
    EXPECT_TRUE(qcontrol::SseEvent(&record).data().empty());
    record.id = id;
    record.id_len = 1;
    record.data = data;
    record.data_len = 4;
    EXPECT_EQ(empty_name.id(), std::string_view("a"));
    EXPECT_EQ(id[1], 'Z');
    EXPECT_FALSE(empty_name.retry().has_value());
    EXPECT_EQ(empty_name.data(), std::string_view("ping"));
    EXPECT_EQ(data[4], 'Z');
    EXPECT_FALSE(empty_name.can_mutate());
    EXPECT_FALSE(empty_name.set_event_name("status"));
    EXPECT_FALSE(empty_name.clear_data());

    record.event_name = name;
    record.event_name_len = 7;
    record.has_retry_ms = 1;
    record.retry_ms = 0;
    const qcontrol::SseEvent present(&record);
    EXPECT_EQ(present.event_name(), std::string_view("message"));
    EXPECT_EQ(name[7], 'Z');
    ASSERT_TRUE(present.retry().has_value());
    EXPECT_EQ(*present.retry(), 0u);
    char bad[] = {'\xff'};
    record.data = bad;
    record.data_len = 1;
    EXPECT_FALSE(qcontrol::SseEvent(&record).data_utf8().has_value());

    qcontrol_sse_close_event_t closed{};
    closed.reason = QCONTROL_HTTP_CLOSE_PARSE_ERROR;
    EXPECT_EQ(qcontrol::SseCloseEvent(&closed).reason(), qcontrol::HttpCloseReason::parse_error);
}

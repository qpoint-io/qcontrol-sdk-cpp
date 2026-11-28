/**
 * @file tests/netstat.cpp
 * @brief Netstat decoding against a batch the system C compiler laid out.
 *
 * The test compiles tests/c/netstat_events_fixture.c with the public C
 * headers, runs that program, and reads the records back through
 * NetstatEvents. A record built in this file covers an unknown enum value
 * inside a known type. Nothing here loads a plugin into qcontrol, and a
 * plugin target does not compile the fixture.
 */

#include <qcontrol/plugin.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

static_assert(sizeof(qcontrol_netstat_event_t) == 64);
static_assert(sizeof(qcontrol_netstat_endpoint_t) == 20);
static_assert(offsetof(qcontrol_netstat_event_t, type) == 0);
static_assert(offsetof(qcontrol_netstat_event_t, flags) == 2);
static_assert(offsetof(qcontrol_netstat_event_t, pid) == 4);
static_assert(offsetof(qcontrol_netstat_event_t, at_ns) == 8);
static_assert(offsetof(qcontrol_netstat_event_t, instance) == 16);
static_assert(offsetof(qcontrol_netstat_event_t, body) == 24);
static_assert(offsetof(qcontrol_netstat_endpoint_t, family) == 0);
static_assert(offsetof(qcontrol_netstat_endpoint_t, port) == 2);
static_assert(offsetof(qcontrol_netstat_endpoint_t, addr) == 4);
static_assert(std::random_access_iterator<qcontrol::NetstatEvents::iterator>);
static_assert(std::variant_size_v<qcontrol::NetstatEventKind> == 18);

namespace {

/**
 * Quote one path for the command processor.
 * The fixture paths can contain spaces. The quotes keep them one argument.
 */
std::string quote(std::string_view text) {
    std::string out;
    out.push_back('"');
    out.append(text);
    out.push_back('"');
    return out;
}

/**
 * Run one command and return its status.
 * On Windows, `system` hands the text to `cmd.exe`, and a command whose
 * first character is a quote loses its first and last quote. Wrapping the
 * whole command in one more pair leaves the path quotes in place.
 */
int run_command(const std::string& command) {
#ifdef _WIN32
    if (!command.empty() && command.front() == '"') {
        const std::string wrapped = "\"" + command + "\"";
        return std::system(wrapped.c_str());
    }
#endif
    return std::system(command.c_str());
}

/**
 * Compile and run the C fixture, returning the records it wrote.
 * `$CC` is the compiler when it is set. Otherwise the command is `cc`,
 * the same compiler the SDK build uses for C. The bytes are copied into
 * C++ records so a later read does not depend on the file staying open.
 */
std::vector<qcontrol_netstat_event_t> build_batch() {
    const char* compiler_env = std::getenv("CC");
    const std::string compiler = (compiler_env != nullptr && compiler_env[0] != '\0') ? compiler_env : "cc";
    const std::filesystem::path scratch = std::filesystem::temp_directory_path() / "qcontrol-cpp-netstat-fixture";
    std::filesystem::create_directories(scratch);
    const std::filesystem::path exe = scratch / "fixture.exe";
    const std::filesystem::path batch = scratch / "batch.bin";

    const std::string compile = compiler + " -I " + quote(QCONTROL_NETSTAT_INCLUDE_DIR) + " -o " +
                                quote(exe.string()) + " " + quote(QCONTROL_NETSTAT_FIXTURE_SOURCE);
    EXPECT_EQ(run_command(compile), 0) << compile;

    const std::string run = quote(exe.string()) + " " + quote(batch.string());
    EXPECT_EQ(run_command(run), 0) << run;

    std::ifstream input(batch, std::ios::binary);
    const std::vector<char> bytes(std::istreambuf_iterator<char>(input), {});
    EXPECT_FALSE(bytes.empty());
    EXPECT_EQ(bytes.size() % sizeof(qcontrol_netstat_event_t), 0u);
    std::vector<qcontrol_netstat_event_t> records(bytes.size() / sizeof(qcontrol_netstat_event_t));
    if (!bytes.empty()) {
        std::memcpy(records.data(), bytes.data(), bytes.size());
    }
    return records;
}

/** An endpoint with one address byte set and the rest zero. */
qcontrol::Endpoint endpoint(qcontrol::Family family, std::uint16_t port, std::uint8_t first) {
    qcontrol::Endpoint value = qcontrol::Endpoint::unspecified;
    value.family = family;
    value.port = port;
    value.addr[0] = first;
    return value;
}

struct NoNetstat {};

struct Blocks {
    qcontrol::StreamAction on(const qcontrol::NetstatEvents&);
};

struct WithState {
    void on(int&, const qcontrol::NetstatEvents&);
};

template <class T>
constexpr bool registers_netstat() {
    return requires { qcontrol::plugin<T>("n").on_netstat(&T::on); };
}

struct CountPlugin {
    static std::size_t seen;

    void on(const qcontrol::NetstatEvents& events) const { seen = events.size(); }
};

std::size_t CountPlugin::seen = 0;

}  // namespace

static_assert(!registers_netstat<Blocks>());
static_assert(!registers_netstat<WithState>());

TEST(Netstat, CBatchDecodesInOrder) {
    const std::vector<qcontrol_netstat_event_t> records = build_batch();
    const qcontrol::NetstatEvents batch(records.data(), records.size());
    const qcontrol::Instance instance{7};
    const std::vector<qcontrol::NetstatEventKind> expected = {
        qcontrol::Opened{instance, qcontrol::Protocol::tcp, qcontrol::Family::ipv4, true},
        qcontrol::Connecting{instance, endpoint(qcontrol::Family::ipv4, 443, 10)},
        qcontrol::Connected{instance, endpoint(qcontrol::Family::ipv6, 443, 32)},
        qcontrol::ConnectFailed{instance, std::nullopt},
        qcontrol::ConnectAbandoned{instance},
        qcontrol::LocalEndpoint{instance, endpoint(qcontrol::Family::ipv4, 55000, 127)},
        qcontrol::PeerEndpoint{instance, endpoint(qcontrol::Family::ipv6, 8443, 253)},
        qcontrol::Transferred{instance, qcontrol::Direction::send, 1500, std::nullopt, false, false},
        qcontrol::TransferFailed{instance, qcontrol::Direction::recv, endpoint(qcontrol::Family::ipv4, 53, 8)},
        qcontrol::NamesClosed{instance},
        qcontrol::Ended{instance, qcontrol::InstanceEnd::replaced},
        qcontrol::ProcessArmed{},
        qcontrol::ProcessEnded{},
        qcontrol::Watermark{1700000000000000000ull},
        qcontrol::Unknown{10, 20, qcontrol::UnknownCause::records_lost},
        qcontrol::Losses{qcontrol::TransportTotals{100, 1, 2, 3, 4}},
        qcontrol::Stopped{},
        qcontrol::Transferred{instance, qcontrol::Direction::recv, 9, qcontrol::Endpoint::unspecified, true, true},
        qcontrol::Unrecognized{60000},
    };

    ASSERT_EQ(batch.size(), expected.size());
    EXPECT_EQ(batch.end() - batch.begin(), static_cast<std::ptrdiff_t>(batch.size()));
    std::size_t index = 0;
    for (const qcontrol::NetstatEvent& event : batch) {
        EXPECT_EQ(event.pid, 4242u) << index;
        EXPECT_EQ(event.at_ns, 1000u + index) << index;
        EXPECT_EQ(event.kind, expected[index]) << index;
        EXPECT_EQ(batch[index], event) << index;
        ++index;
    }
    EXPECT_EQ(batch.begin()[2].kind, expected[2]);
    EXPECT_EQ((batch.begin() + 2)[0].kind, expected[2]);

    CountPlugin::seen = 0;
    const auto desc = qcontrol::plugin<CountPlugin>("netstat-count").on_netstat(&CountPlugin::on).descriptor();
    ASSERT_NE(desc.on_netstat, nullptr);
    desc.on_netstat(records.data(), records.size());
    EXPECT_EQ(CountPlugin::seen, expected.size());
}

TEST(Netstat, UnknownValuesAndAnEmptyBatch) {
    const auto unregistered = qcontrol::plugin<NoNetstat>("none").descriptor();
    EXPECT_EQ(unregistered.on_netstat, nullptr);

    qcontrol_netstat_event_t raw{};
    raw.type = QCONTROL_NETSTAT_EVENT_OPENED;
    raw.pid = 1;
    raw.body.opened.protocol = 77;
    raw.body.opened.family = QCONTROL_NETSTAT_ADDR_IPV4;
    const qcontrol::NetstatEvents bad_protocol(&raw, 1);
    EXPECT_EQ(bad_protocol[0].kind, qcontrol::NetstatEventKind{qcontrol::Unrecognized{QCONTROL_NETSTAT_EVENT_OPENED}});

    raw.body.opened.protocol = QCONTROL_NETSTAT_PROTO_UDP;
    raw.body.opened.family = QCONTROL_NETSTAT_ADDR_IPV6;
    const qcontrol::NetstatEvents udp(&raw, 1);
    const qcontrol::NetstatEventKind udp_opened{
        qcontrol::Opened{qcontrol::Instance{}, qcontrol::Protocol::udp, qcontrol::Family::ipv6, false}};
    EXPECT_EQ(udp[0].kind, udp_opened);

    raw.body.opened.protocol = QCONTROL_NETSTAT_PROTO_TCP;
    raw.body.opened.family = 200;
    const qcontrol::NetstatEvents odd_family(&raw, 1);
    const qcontrol::NetstatEventKind unspecified_family{
        qcontrol::Opened{qcontrol::Instance{}, qcontrol::Protocol::tcp, qcontrol::Family::unspecified, false}};
    EXPECT_EQ(odd_family[0].kind, unspecified_family);

    raw = {};
    raw.type = QCONTROL_NETSTAT_EVENT_TRANSFERRED;
    raw.body.transfer.direction = 0;
    const qcontrol::NetstatEvents bad_direction(&raw, 1);
    EXPECT_EQ(bad_direction[0].kind,
              qcontrol::NetstatEventKind{qcontrol::Unrecognized{QCONTROL_NETSTAT_EVENT_TRANSFERRED}});

    raw = {};
    raw.type = QCONTROL_NETSTAT_EVENT_ENDED;
    raw.body.ended.reason = QCONTROL_NETSTAT_INSTANCE_CLOSED;
    const qcontrol::NetstatEvents closed(&raw, 1);
    EXPECT_EQ(closed[0].kind, (qcontrol::NetstatEventKind{qcontrol::Ended{qcontrol::Instance{}, qcontrol::InstanceEnd::closed}}));

    raw.body.ended.reason = 9;
    const qcontrol::NetstatEvents bad_reason(&raw, 1);
    EXPECT_EQ(bad_reason[0].kind, qcontrol::NetstatEventKind{qcontrol::Unrecognized{QCONTROL_NETSTAT_EVENT_ENDED}});

    raw = {};
    raw.type = QCONTROL_NETSTAT_EVENT_UNKNOWN;
    raw.body.unknown.cause = 9;
    const qcontrol::NetstatEvents bad_cause(&raw, 1);
    EXPECT_EQ(bad_cause[0].kind, qcontrol::NetstatEventKind{qcontrol::Unrecognized{QCONTROL_NETSTAT_EVENT_UNKNOWN}});

    raw = {};
    raw.type = 0;
    const qcontrol::NetstatEvents no_type(&raw, 1);
    EXPECT_EQ(no_type[0].kind, qcontrol::NetstatEventKind{qcontrol::Unrecognized{0}});

    const qcontrol::NetstatEvents empty(nullptr, 5);
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.size(), 0u);
    EXPECT_EQ(empty.begin(), empty.end());

    EXPECT_EQ(qcontrol::Endpoint::unspecified.family, qcontrol::Family::unspecified);
    EXPECT_EQ(qcontrol::Endpoint::unspecified.port, 0);
    EXPECT_EQ(qcontrol::Endpoint::unspecified.addr, (std::array<std::uint8_t, 16>{}));
}

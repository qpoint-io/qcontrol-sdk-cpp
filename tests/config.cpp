/**
 * @file tests/config.cpp
 * @brief Init and config trampoline checks against the C status buffer.
 *
 * Each case is its own author type because the SDK keeps one object per
 * type. The cases call the C function pointers from `descriptor()`. This
 * file does not export `qcontrol_plugin`.
 */

#include <qcontrol/plugin.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

std::atomic<int> g_allocations{0};
std::atomic<bool> g_count_allocations{false};

struct ExactBytes {
    static std::string seen;
    static const char* data;
    static std::size_t size;

    qcontrol::Status init(std::string_view config) {
        size = config.size();
        if (config.empty()) {
            seen.clear();
            data = nullptr;
        } else {
            seen.assign(config.data(), config.size());
            data = config.data();
        }
        return qcontrol::ok;
    }
};

std::string ExactBytes::seen;
const char* ExactBytes::data = nullptr;
std::size_t ExactBytes::size = 0;

struct ReturnsOk {
    qcontrol::Status init(std::string_view) const { return qcontrol::ok; }
};

struct RejectsConfig {
    qcontrol::Status init(std::string_view) const {
        throw qcontrol::invalid_config("field missing");
    }
};

struct ThrowsOther {
    qcontrol::Status init(std::string_view) const { throw std::runtime_error("boom-msg"); }
};

struct ThrowsInt {
    qcontrol::Status init(std::string_view) const { throw 1; }
};

struct LongMessage {
    qcontrol::Status init(std::string_view) const {
        throw qcontrol::invalid_config("abcdefghij");
    }
};

struct InitFail {
    static int alive;
    static int cleanups;
    static int inits;

    InitFail() { ++alive; }
    ~InitFail() { --alive; }

    qcontrol::Status init(std::string_view) {
        ++inits;
        throw std::runtime_error("init-fail");
    }

    void cleanup() { ++cleanups; }
};

int InitFail::alive = 0;
int InitFail::cleanups = 0;
int InitFail::inits = 0;

struct CtorFail {
    static int inits;

    CtorFail() { throw std::runtime_error("ctor-fail"); }
    qcontrol::Status init(std::string_view) {
        ++inits;
        return qcontrol::ok;
    }
};

int CtorFail::inits = 0;

struct Sticky {
    static Sticky* self;
    int value = 4;

    qcontrol::Status init(std::string_view) {
        self = this;
        return qcontrol::ok;
    }

    qcontrol::Status config(std::string_view) const { throw std::runtime_error("keep"); }
};

Sticky* Sticky::self = nullptr;

struct Mutate {
    static Mutate* self;
    int value = 4;

    qcontrol::Status init(std::string_view) {
        self = this;
        return qcontrol::ok;
    }

    qcontrol::Status config(std::string_view) {
        value = 11;
        throw std::runtime_error("after");
    }
};

Mutate* Mutate::self = nullptr;

struct ThrowOp {
    qcontrol::FileOpAction op(const qcontrol::FileOpEvent&) const {
        throw std::runtime_error("op");
    }
};

struct BlockOp {
    qcontrol::FileOpAction op(const qcontrol::FileOpEvent&) const { return qcontrol::block; }
};

struct ErrnoOp {
    qcontrol::FileOpAction op(const qcontrol::FileOpEvent&) const {
        return qcontrol::block_errno(5);
    }
};

struct NetstatThrow {
    static int calls;

    void on(const qcontrol::NetstatEvents&) {
        ++calls;
        throw std::runtime_error("ns");
    }
};

int NetstatThrow::calls = 0;

struct Quiet {
    qcontrol::Status init(std::string_view) const { return qcontrol::ok; }
};

struct BoomDtor {
    qcontrol::Status init(std::string_view) const { throw std::runtime_error("init"); }
    ~BoomDtor() noexcept(false) { throw std::runtime_error("dtor"); }
};

/**
 * A stand-in for an exception whose `what()` throws.
 * `std::exception::what()` is noexcept, so a real exception cannot do this.
 * The trampoline reads messages through `read_what` for that reason.
 */
struct ThrowsWhat {
    const char* what() const { throw std::runtime_error("hidden"); }
};

/**
 * Run one init trampoline and return the host status.
 * `config` null means the host passed no view record.
 */
int call_init(qcontrol_plugin_init_fn init, const qcontrol_string_view_t* config, char* error,
              std::size_t cap) {
    return init(config, error, cap);
}

}  // namespace

/**
 * Count heap traffic while a test asks for it.
 * The success-path trampoline is supposed to use placement new only.
 * Replacing the global allocator makes that observable. Aligned
 * allocation stays on the toolchain default so over-aligned library
 * types are not paired with the wrong deallocator.
 */
void* operator new(std::size_t size) {
    if (g_count_allocations.load(std::memory_order_relaxed)) {
        g_allocations.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) { return ::operator new(size); }

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}

void operator delete(void* memory, const std::nothrow_t&) noexcept { std::free(memory); }
void operator delete[](void* memory, const std::nothrow_t&) noexcept { std::free(memory); }

TEST(Config, StringViewIsTheHostBytes) {
    const auto desc = qcontrol::plugin<ExactBytes>("exact").on_init(&ExactBytes::init).descriptor();
    char raw[6] = {'a', 'b', 'c', 'X', 'Y', 'Z'};
    qcontrol_string_view_t view{raw, 3};
    char error[8] = {};

    EXPECT_EQ(call_init(desc.on_init, &view, error, sizeof error), QCONTROL_CONFIG_OK);
    EXPECT_EQ(ExactBytes::size, 3u);
    EXPECT_EQ(ExactBytes::seen, "abc");
    EXPECT_EQ(ExactBytes::data, raw);

    char absent[5] = {'n', 'u', 'l', 'l', '!'};
    qcontrol_string_view_t null_text{absent, 4};
    EXPECT_EQ(call_init(desc.on_init, &null_text, error, sizeof error), QCONTROL_CONFIG_OK);
    EXPECT_EQ(ExactBytes::size, 4u);
    EXPECT_EQ(ExactBytes::seen, "null");
    EXPECT_EQ(ExactBytes::data, absent);

    qcontrol_string_view_t empty{absent, 0};
    EXPECT_EQ(call_init(desc.on_init, &empty, error, sizeof error), QCONTROL_CONFIG_OK);
    EXPECT_EQ(ExactBytes::size, 0u);
    EXPECT_TRUE(ExactBytes::seen.empty());

    EXPECT_EQ(call_init(desc.on_init, nullptr, error, sizeof error), QCONTROL_CONFIG_OK);
    EXPECT_EQ(ExactBytes::size, 0u);
    EXPECT_TRUE(ExactBytes::seen.empty());
}

TEST(Config, StatusCodesAndErrorBuffer) {
    char error[32];

    {
        const auto desc = qcontrol::plugin<ReturnsOk>("ok").on_init(&ReturnsOk::init).descriptor();
        std::memset(error, 0x5a, sizeof error);
        EXPECT_EQ(call_init(desc.on_init, nullptr, error, sizeof error), QCONTROL_CONFIG_OK);
    }

    {
        const auto desc =
            qcontrol::plugin<RejectsConfig>("bad").on_init(&RejectsConfig::init).descriptor();
        std::memset(error, 0x5a, sizeof error);
        EXPECT_EQ(call_init(desc.on_init, nullptr, error, sizeof error), QCONTROL_CONFIG_INVALID);
        EXPECT_STREQ(error, "field missing");
    }

    {
        const auto desc =
            qcontrol::plugin<ThrowsOther>("other").on_init(&ThrowsOther::init).descriptor();
        std::memset(error, 0x5a, sizeof error);
        EXPECT_EQ(call_init(desc.on_init, nullptr, error, sizeof error), 2);
        EXPECT_STREQ(error, "boom-msg");
    }

    {
        const auto desc = qcontrol::plugin<ThrowsInt>("odd").on_init(&ThrowsInt::init).descriptor();
        std::memset(error, 0x5a, sizeof error);
        EXPECT_EQ(call_init(desc.on_init, nullptr, error, sizeof error), 2);
        EXPECT_EQ(static_cast<unsigned char>(error[0]), 0x5au);
    }

    {
        const auto desc =
            qcontrol::plugin<LongMessage>("long").on_init(&LongMessage::init).descriptor();
        char small[8];
        std::memset(small, 0x5a, sizeof small);
        EXPECT_EQ(call_init(desc.on_init, nullptr, small, sizeof small), QCONTROL_CONFIG_INVALID);
        EXPECT_STREQ(small, "abcdefg");
        EXPECT_EQ(small[7], '\0');
    }

    {
        const auto desc =
            qcontrol::plugin<RejectsConfig>("null-buf").on_init(&RejectsConfig::init).descriptor();
        EXPECT_EQ(call_init(desc.on_init, nullptr, nullptr, 32), QCONTROL_CONFIG_INVALID);
        char one = 'Q';
        EXPECT_EQ(call_init(desc.on_init, nullptr, &one, 0), QCONTROL_CONFIG_INVALID);
        EXPECT_EQ(one, 'Q');
    }
}

TEST(Config, InitThrowDestroysWithoutCleanup) {
    InitFail::alive = 0;
    InitFail::cleanups = 0;
    InitFail::inits = 0;
    const auto desc = qcontrol::plugin<InitFail>("init-fail")
                          .on_init(&InitFail::init)
                          .on_cleanup(&InitFail::cleanup)
                          .descriptor();
    char error[32];
    std::memset(error, 0, sizeof error);
    EXPECT_EQ(call_init(desc.on_init, nullptr, error, sizeof error), 2);
    EXPECT_STREQ(error, "init-fail");
    EXPECT_EQ(InitFail::inits, 1);
    EXPECT_EQ(InitFail::cleanups, 0);
    EXPECT_EQ(InitFail::alive, 0);
}

TEST(Config, ConstructorThrowSkipsInit) {
    CtorFail::inits = 0;
    const auto desc = qcontrol::plugin<CtorFail>("ctor").on_init(&CtorFail::init).descriptor();
    char error[32];
    std::memset(error, 0, sizeof error);
    EXPECT_EQ(call_init(desc.on_init, nullptr, error, sizeof error), 2);
    EXPECT_EQ(CtorFail::inits, 0);
    EXPECT_STREQ(error, "ctor-fail");
}

TEST(Config, ConfigThrowDoesNotRollBackFields) {
    {
        const auto desc = qcontrol::plugin<Sticky>("sticky")
                              .on_init(&Sticky::init)
                              .on_config(&Sticky::config)
                              .descriptor();
        ASSERT_EQ(call_init(desc.on_init, nullptr, nullptr, 0), QCONTROL_CONFIG_OK);
        EXPECT_EQ(call_init(desc.on_config, nullptr, nullptr, 0), 2);
        ASSERT_NE(Sticky::self, nullptr);
        EXPECT_EQ(Sticky::self->value, 4);
    }
    {
        const auto desc = qcontrol::plugin<Mutate>("mutate")
                              .on_init(&Mutate::init)
                              .on_config(&Mutate::config)
                              .descriptor();
        ASSERT_EQ(call_init(desc.on_init, nullptr, nullptr, 0), QCONTROL_CONFIG_OK);
        char error[32] = {};
        EXPECT_EQ(call_init(desc.on_config, nullptr, error, sizeof error), 2);
        EXPECT_STREQ(error, "after");
        ASSERT_NE(Mutate::self, nullptr);
        EXPECT_EQ(Mutate::self->value, 11);
    }
}

TEST(Config, OperationalThrowReturnsPass) {
    const auto thrown = qcontrol::plugin<ThrowOp>("throw-op").on_file_op(&ThrowOp::op).descriptor();
    const qcontrol_file_op_action_t passed = thrown.on_file_op(nullptr);
    EXPECT_EQ(passed.type, QCONTROL_FILE_OP_ACTION_PASS);

    const auto blocked = qcontrol::plugin<BlockOp>("block-op").on_file_op(&BlockOp::op).descriptor();
    const qcontrol_file_op_action_t block = blocked.on_file_op(nullptr);
    EXPECT_EQ(block.type, QCONTROL_FILE_OP_ACTION_BLOCK);

    const auto with_errno =
        qcontrol::plugin<ErrnoOp>("errno-op").on_file_op(&ErrnoOp::op).descriptor();
    const qcontrol_file_op_action_t err = with_errno.on_file_op(nullptr);
    EXPECT_EQ(err.type, QCONTROL_FILE_OP_ACTION_BLOCK_ERRNO);
    EXPECT_EQ(err.errno_val, 5);

    NetstatThrow::calls = 0;
    const auto netstat =
        qcontrol::plugin<NetstatThrow>("ns").on_netstat(&NetstatThrow::on).descriptor();
    netstat.on_netstat(nullptr, 0);
    EXPECT_EQ(NetstatThrow::calls, 1);
}

TEST(Config, ThrowingWhatDoesNotEscape) {
    EXPECT_EQ(qcontrol::detail::read_what(ThrowsWhat{}), nullptr);
}

TEST(Config, ThrowingDestructorTerminates) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH(
        {
            const auto desc =
                qcontrol::plugin<BoomDtor>("boom").on_init(&BoomDtor::init).descriptor();
            desc.on_init(nullptr, nullptr, 0);
        },
        ".*");
}

TEST(Config, SuccessPathDoesNotAllocate) {
    const auto desc = qcontrol::plugin<Quiet>("quiet").on_init(&Quiet::init).descriptor();
    g_allocations.store(0, std::memory_order_relaxed);
    g_count_allocations.store(true, std::memory_order_relaxed);
    const int status = call_init(desc.on_init, nullptr, nullptr, 0);
    g_count_allocations.store(false, std::memory_order_relaxed);
    EXPECT_EQ(status, QCONTROL_CONFIG_OK);
    EXPECT_EQ(g_allocations.load(std::memory_order_relaxed), 0);
}

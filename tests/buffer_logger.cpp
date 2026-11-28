/**
 * @file tests/buffer_logger.cpp
 * @brief Host-buffer edits and the file logger.
 *
 * Buffer cases install a small C operation table and check that the C++
 * methods call it. Logger cases write a temp file and a second translation
 * unit. Neither case loads a plugin into qcontrol.
 */

#include <qcontrol/buffer.hpp>
#include <qcontrol/log.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

void write_from_other_tu(qcontrol::Logger& logger, std::string_view line);

namespace {

std::atomic<int> g_allocations{0};
std::atomic<bool> g_count_allocations{false};

/**
 * Bytes owned by the test, plus the counters the C callbacks update.
 * `raw[len]` is a sentinel past the host size so a view that ignores
 * `len` would observe it.
 */
struct Store {
    char raw[64];
    std::size_t len;
    int mutations;
    std::size_t last_needle_len;
};

Store* store_of(void* context) { return static_cast<Store*>(context); }

void remember(Store* store, const char* needle, std::size_t needle_len) {
    ++store->mutations;
    store->last_needle_len = needle_len;
    (void)needle;
}

std::size_t find_in(const Store* store, const char* needle, std::size_t needle_len) {
    if (needle == nullptr || needle_len == 0 || needle_len > store->len) {
        return static_cast<std::size_t>(-1);
    }
    for (std::size_t i = 0; i + needle_len <= store->len; ++i) {
        if (std::memcmp(store->raw + i, needle, needle_len) == 0) {
            return i;
        }
    }
    return static_cast<std::size_t>(-1);
}

void shift_open(Store* store, std::size_t pos, std::size_t count) {
    std::memmove(store->raw + pos + count, store->raw + pos, store->len - pos);
    store->len += count;
}

void shift_closed(Store* store, std::size_t pos, std::size_t count) {
    std::memmove(store->raw + pos, store->raw + pos + count, store->len - (pos + count));
    store->len -= count;
}

extern "C" {

std::size_t store_len(void* context) { return store_of(context)->len; }

const char* store_data(void* context) { return store_of(context)->raw; }

int store_contains(void* context, const char* needle, std::size_t needle_len) {
    Store* store = store_of(context);
    remember(store, needle, needle_len);
    return find_in(store, needle, needle_len) != static_cast<std::size_t>(-1);
}

int store_starts_with(void* context, const char* prefix, std::size_t prefix_len) {
    Store* store = store_of(context);
    remember(store, prefix, prefix_len);
    if (prefix_len > store->len) {
        return 0;
    }
    return std::memcmp(store->raw, prefix, prefix_len) == 0;
}

int store_ends_with(void* context, const char* suffix, std::size_t suffix_len) {
    Store* store = store_of(context);
    remember(store, suffix, suffix_len);
    if (suffix_len > store->len) {
        return 0;
    }
    return std::memcmp(store->raw + store->len - suffix_len, suffix, suffix_len) == 0;
}

std::size_t store_index_of(void* context, const char* needle, std::size_t needle_len) {
    Store* store = store_of(context);
    remember(store, needle, needle_len);
    return find_in(store, needle, needle_len);
}

void store_prepend(void* context, const char* data, std::size_t len) {
    Store* store = store_of(context);
    remember(store, data, len);
    shift_open(store, 0, len);
    if (len > 0) {
        std::memcpy(store->raw, data, len);
    }
}

void store_append(void* context, const char* data, std::size_t len) {
    Store* store = store_of(context);
    remember(store, data, len);
    if (len > 0) {
        std::memcpy(store->raw + store->len, data, len);
    }
    store->len += len;
}

int store_replace(void* context, const char* needle, std::size_t needle_len, const char* replacement,
                  std::size_t replacement_len) {
    Store* store = store_of(context);
    remember(store, needle, needle_len);
    const std::size_t at = find_in(store, needle, needle_len);
    if (at == static_cast<std::size_t>(-1)) {
        return 0;
    }
    shift_closed(store, at, needle_len);
    shift_open(store, at, replacement_len);
    if (replacement_len > 0) {
        std::memcpy(store->raw + at, replacement, replacement_len);
    }
    return 1;
}

std::size_t store_replace_all(void* context, const char* needle, std::size_t needle_len,
                              const char* replacement, std::size_t replacement_len) {
    std::size_t count = 0;
    while (store_replace(context, needle, needle_len, replacement, replacement_len) != 0) {
        ++count;
    }
    return count;
}

int store_remove(void* context, const char* needle, std::size_t needle_len) {
    return store_replace(context, needle, needle_len, nullptr, 0);
}

std::size_t store_remove_all(void* context, const char* needle, std::size_t needle_len) {
    return store_replace_all(context, needle, needle_len, nullptr, 0);
}

void store_clear(void* context) {
    Store* store = store_of(context);
    ++store->mutations;
    store->len = 0;
}

void store_set(void* context, const char* data, std::size_t len) {
    Store* store = store_of(context);
    remember(store, data, len);
    store->len = len;
    if (len > 0) {
        std::memcpy(store->raw, data, len);
    }
}

void store_insert_at(void* context, std::size_t pos, const char* data, std::size_t len) {
    Store* store = store_of(context);
    remember(store, data, len);
    shift_open(store, pos, len);
    if (len > 0) {
        std::memcpy(store->raw + pos, data, len);
    }
}

void store_remove_range(void* context, std::size_t start, std::size_t end) {
    Store* store = store_of(context);
    ++store->mutations;
    shift_closed(store, start, end - start);
}

}  // extern "C"

qcontrol_buffer_ops_t store_ops() {
    qcontrol_buffer_ops_t ops{};
    ops.len = store_len;
    ops.data = store_data;
    ops.contains = store_contains;
    ops.starts_with = store_starts_with;
    ops.ends_with = store_ends_with;
    ops.index_of = store_index_of;
    ops.prepend = store_prepend;
    ops.append = store_append;
    ops.replace = store_replace;
    ops.replace_all = store_replace_all;
    ops.remove = store_remove;
    ops.remove_all = store_remove_all;
    ops.clear = store_clear;
    ops.set = store_set;
    ops.insert_at = store_insert_at;
    ops.remove_range = store_remove_range;
    return ops;
}

struct HostBuffer {
    Store store{};
    qcontrol_buffer_ops_t ops = store_ops();
    qcontrol_buffer_t handle{&store, &ops};

    explicit HostBuffer(std::string_view initial) {
        store.len = initial.size();
        if (!initial.empty()) {
            std::memcpy(store.raw, initial.data(), initial.size());
        }
        if (store.len < sizeof store.raw) {
            store.raw[store.len] = 'Q';
        }
    }
};

std::string host_text(const Store& store) { return std::string(store.raw, store.len); }

std::filesystem::path temp_log(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/**
 * Publish `QCONTROL_LOG_FILE` for one test and put the previous value back.
 * On Windows the logger reads the process environment block, so the CRT
 * `putenv` snapshot is not the value under test.
 */
class LogPathGuard {
public:
    explicit LogPathGuard(const std::filesystem::path& path) {
#if defined(_WIN32)
        char previous[4096];
        const DWORD length = GetEnvironmentVariableA("QCONTROL_LOG_FILE", previous, sizeof previous);
        if (length > 0 && length < sizeof previous) {
            had_ = true;
            previous_.assign(previous, length);
        }
        SetEnvironmentVariableA("QCONTROL_LOG_FILE", path.string().c_str());
#else
        if (const char* env = std::getenv("QCONTROL_LOG_FILE")) {
            had_ = true;
            previous_ = env;
        }
        setenv("QCONTROL_LOG_FILE", path.string().c_str(), 1);
#endif
    }

    ~LogPathGuard() {
#if defined(_WIN32)
        SetEnvironmentVariableA("QCONTROL_LOG_FILE", had_ ? previous_.c_str() : nullptr);
#else
        if (had_) {
            setenv("QCONTROL_LOG_FILE", previous_.c_str(), 1);
        } else {
            unsetenv("QCONTROL_LOG_FILE");
        }
#endif
    }

    LogPathGuard(const LogPathGuard&) = delete;
    LogPathGuard& operator=(const LogPathGuard&) = delete;

private:
    bool had_ = false;
    std::string previous_;
};

class ClearedLogPath {
public:
    ClearedLogPath() {
#if defined(_WIN32)
        char previous[4096];
        const DWORD length = GetEnvironmentVariableA("QCONTROL_LOG_FILE", previous, sizeof previous);
        if (length > 0 && length < sizeof previous) {
            had_ = true;
            previous_.assign(previous, length);
        }
        SetEnvironmentVariableA("QCONTROL_LOG_FILE", nullptr);
#else
        if (const char* env = std::getenv("QCONTROL_LOG_FILE")) {
            had_ = true;
            previous_ = env;
        }
        unsetenv("QCONTROL_LOG_FILE");
#endif
    }

    ~ClearedLogPath() {
#if defined(_WIN32)
        if (had_) {
            SetEnvironmentVariableA("QCONTROL_LOG_FILE", previous_.c_str());
        }
#else
        if (had_) {
            setenv("QCONTROL_LOG_FILE", previous_.c_str(), 1);
        }
#endif
    }

private:
    bool had_ = false;
    std::string previous_;
};

}  // namespace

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

TEST(Buffer, InspectionUsesHostBytesWithoutAllocating) {
    HostBuffer host("abc");
    host.store.raw[3] = 'Q';
    qcontrol::Buffer buffer(&host.handle);
    const qcontrol::BufferView view = buffer;

    g_allocations.store(0, std::memory_order_relaxed);
    g_count_allocations.store(true, std::memory_order_relaxed);
    const std::size_t size = view.size();
    const bool is_empty = view.empty();
    const auto bytes = view.bytes();
    const auto text = view.text();
    const auto utf8 = view.text_utf8();
    const bool contains = view.contains(std::string_view("ab"));
    const bool starts = view.starts_with(std::string_view("a"));
    const bool ends = view.ends_with(std::string_view("c"));
    const auto found = view.find(std::string_view("b"));
    const char needle_bytes[] = {'a', '\0', 'b'};
    const std::span<const std::byte> needle(reinterpret_cast<const std::byte*>(needle_bytes), 3);
    const bool missing = view.contains(needle);
    g_count_allocations.store(false, std::memory_order_relaxed);

    EXPECT_EQ(g_allocations.load(std::memory_order_relaxed), 0);
    EXPECT_EQ(size, 3u);
    EXPECT_FALSE(is_empty);
    EXPECT_EQ(text, std::string_view("abc"));
    ASSERT_TRUE(utf8.has_value());
    EXPECT_EQ(*utf8, std::string_view("abc"));
    ASSERT_EQ(bytes.size(), 3u);
    EXPECT_EQ(static_cast<char>(bytes[0]), 'a');
    EXPECT_EQ(host.store.raw[3], 'Q');
    EXPECT_TRUE(contains);
    EXPECT_TRUE(starts);
    EXPECT_TRUE(ends);
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(*found, 1u);
    EXPECT_FALSE(missing);
    EXPECT_EQ(host.store.last_needle_len, 3u);

    const std::span<const std::byte> prefix(reinterpret_cast<const std::byte*>(needle_bytes), 1);
    EXPECT_TRUE(view.starts_with(prefix));
    EXPECT_TRUE(view.ends_with(std::span<const std::byte>(reinterpret_cast<const std::byte*>("c"), 1)));
    const auto found_bytes = view.find(prefix);
    ASSERT_TRUE(found_bytes.has_value());
    EXPECT_EQ(*found_bytes, 0u);
}

TEST(Buffer, InvalidUtf8StaysUnchanged) {
    const char raw[] = {'h', static_cast<char>(0xFF)};
    HostBuffer host(std::string_view(raw, 2));
    const qcontrol::BufferView view(&host.handle);
    EXPECT_EQ(view.text(), std::string_view(raw, 2));
    EXPECT_FALSE(view.text_utf8().has_value());
    EXPECT_EQ(view.text().find('<'), std::string_view::npos);
}

TEST(Buffer, EditsCallTheHostAndStayInsideItsSize) {
    HostBuffer host("ab-ab");
    qcontrol::Buffer buffer(&host.handle);
    const int before = host.store.mutations;

    EXPECT_THROW(buffer.insert(buffer.size() + 1, std::string_view("z")), std::out_of_range);
    EXPECT_THROW(buffer.remove_range(0, buffer.size() + 1), std::out_of_range);
    EXPECT_EQ(host.store.mutations, before);

    const std::byte extra[] = {std::byte{'X'}};
    buffer.append(std::span<const std::byte>(extra, 1));
    EXPECT_EQ(buffer.size(), host.store.len);
    EXPECT_EQ(buffer.text(), host_text(host.store));
    EXPECT_EQ(buffer.text(), std::string_view("ab-abX"));

    buffer.prepend(std::string_view("Q"));
    buffer.insert(1, std::string_view("-"));
    EXPECT_TRUE(buffer.replace(std::string_view("ab"), std::string_view("Z")));
    EXPECT_FALSE(buffer.replace(std::string_view("missing"), std::string_view("nope")));
    EXPECT_EQ(buffer.replace_all(std::string_view("ab"), std::string_view("Y")), 1u);
    EXPECT_TRUE(buffer.remove(std::string_view("-")));
    EXPECT_EQ(buffer.remove_all(std::string_view("Y")), 1u);
    buffer.remove_range(0, 1);
    buffer.assign(std::string_view("ok"));
    EXPECT_EQ(buffer.text(), std::string_view("ok"));
    EXPECT_EQ(buffer.size(), host.store.len);
    const std::byte from[] = {std::byte{'o'}};
    const std::byte to[] = {std::byte{'Z'}};
    EXPECT_TRUE(buffer.replace(std::span<const std::byte>(from, 1), std::span<const std::byte>(to, 1)));
    EXPECT_EQ(buffer.text(), std::string_view("Zk"));

    const std::byte cleared[] = {std::byte{'n'}};
    buffer.assign(std::span<const std::byte>(cleared, 1));
    buffer.clear();
    const std::byte head[] = {std::byte{'a'}};
    const std::byte tail[] = {std::byte{'b'}};
    buffer.append(std::string_view("b"));
    buffer.prepend(std::span<const std::byte>(head, 1));
    buffer.insert(1, std::span<const std::byte>(tail, 1));
    EXPECT_EQ(buffer.replace_all(std::span<const std::byte>(tail, 1), std::span<const std::byte>(head, 1)), 2u);
    EXPECT_EQ(buffer.remove_all(std::span<const std::byte>(head, 1)), 3u);
    EXPECT_FALSE(buffer.remove(std::span<const std::byte>(tail, 1)));
    buffer.clear();
    EXPECT_TRUE(buffer.empty());
    EXPECT_EQ(buffer.size(), 0u);
    EXPECT_EQ(host.store.len, 0u);
    EXPECT_GT(host.store.mutations, before);
}

TEST(Logger, OpenWriteAndReentrancy) {
    static_assert(noexcept(std::declval<qcontrol::Logger&>().close()));

    const auto path_a = temp_log("qcontrol-cpp-log-a.txt");
    const auto path_b = temp_log("qcontrol-cpp-log-b.txt");
    std::filesystem::remove(path_a);
    std::filesystem::remove(path_b);

    {
        qcontrol::Logger early;
        early.write("before-open");
        EXPECT_FALSE(std::filesystem::exists(path_a));
    }

    {
        LogPathGuard guard(path_a);
        qcontrol::Logger logger;
        logger.open();
        logger.write("from-env");
        const std::string text = read_file(path_a);
        EXPECT_NE(text.find("from-env\n"), std::string::npos);
        EXPECT_EQ(text.find("before-open"), std::string::npos);
        logger.open(path_b);
        logger.write("still-a");
        EXPECT_NE(read_file(path_a).find("still-a\n"), std::string::npos);
        EXPECT_FALSE(std::filesystem::exists(path_b));

        const auto before = read_file(path_a);
        qcontrol::detail::log_in_progress = true;
        logger.write("hidden");
        write_from_other_tu(logger, "other-hidden");
        qcontrol::detail::log_in_progress = false;
        EXPECT_EQ(read_file(path_a), before);

        logger.close();
        logger.close();
        logger.write("after-close");
        EXPECT_EQ(read_file(path_a).find("after-close"), std::string::npos);
    }

    {
        qcontrol::Logger logger;
        logger.open(path_b);
        logger.write("explicit");
        EXPECT_NE(read_file(path_b).find("explicit\n"), std::string::npos);
    }

    std::filesystem::remove(path_a);
    std::filesystem::remove(path_b);
}

TEST(Logger, DefaultPathIsTmpQcontrolLog) {
    ClearedLogPath cleared;
    std::filesystem::create_directories("/tmp");
    const std::filesystem::path path = "/tmp/qcontrol.log";
    const std::string token = "qcontrol-cpp-default-path";
    {
        qcontrol::Logger logger;
        logger.open();
        logger.write(token);
    }
    const std::string text = read_file(path);
    EXPECT_NE(text.find(token + "\n"), std::string::npos);
}

/**
 * @file qcontrol/process.hpp
 * @brief Borrowed process identity and ancestor lineage.
 *
 * Copying a view copies the pointer and length, not the path bytes. The bytes
 * remain the host's and die with the callback that received them. Lineage is
 * nearest ancestor first, which is the order of the host array.
 */
#ifndef QCONTROL_PROCESS_HPP
#define QCONTROL_PROCESS_HPP

#include <qcontrol/process.h>

#include "bytes.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace qcontrol {

namespace detail {
/**
 * Fit a host pid into the `int32_t` the C++ view returns.
 * A value outside that range becomes the nearer bound. A pid the host
 * stored in a wider `pid_t` still has to be representable to the plugin.
 */
inline constexpr std::int32_t saturate_i32(std::int64_t value) noexcept {
    constexpr std::int64_t lo = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t hi = std::numeric_limits<std::int32_t>::max();
    if (value > hi) {
        return static_cast<std::int32_t>(hi);
    }
    if (value < lo) {
        return static_cast<std::int32_t>(lo);
    }
    return static_cast<std::int32_t>(value);
}
}  // namespace detail

/**
 * One ancestor in the host lineage array.
 * The member layout matches `qcontrol_process_lineage_entry_t`, so a span
 * of this type can address the host array without copying paths.
 */
class ProcessLineageEntry {
public:
    std::int32_t pid() const { return detail::saturate_i32(static_cast<std::int64_t>(pid_host)); }

    /** Host path bytes, or empty when the pointer is null or the length is 0. */
    std::string_view exec_path() const { return borrowed_text(path_host, path_len_host); }

private:
    friend constexpr bool lineage_layout_ok() noexcept;

    pid_t pid_host;
    const char* path_host;
    std::size_t path_len_host;
};

/**
 * The view type and the host record have to be the same bytes.
 * `lineage()` casts the host array to this type. A size or offset mismatch
 * would make that cast read the wrong pid or path.
 */
constexpr bool lineage_layout_ok() noexcept {
    static_assert(sizeof(ProcessLineageEntry) == sizeof(qcontrol_process_lineage_entry_t));
    static_assert(alignof(ProcessLineageEntry) == alignof(qcontrol_process_lineage_entry_t));
    static_assert(offsetof(ProcessLineageEntry, pid_host) == offsetof(qcontrol_process_lineage_entry_t, pid));
    static_assert(offsetof(ProcessLineageEntry, path_host) ==
                  offsetof(qcontrol_process_lineage_entry_t, exec_path));
    static_assert(offsetof(ProcessLineageEntry, path_len_host) ==
                  offsetof(qcontrol_process_lineage_entry_t, exec_path_len));
    return true;
}

inline constexpr bool lineage_layout_checked = lineage_layout_ok();

/**
 * The process the host attributed to one event, plus its ancestors.
 * A null record reads as pid 0, an empty path, and an empty lineage.
 */
class ProcessIdentity {
public:
    explicit ProcessIdentity(const qcontrol_process_identity_t* identity) noexcept : identity_(identity) {}

    std::int32_t pid() const {
        if (identity_ == nullptr) {
            return 0;
        }
        return detail::saturate_i32(static_cast<std::int64_t>(identity_->pid));
    }

    std::string_view exec_path() const {
        if (identity_ == nullptr) {
            return {};
        }
        return borrowed_text(identity_->exec_path, identity_->exec_path_len);
    }

    /**
     * Ancestors, nearest first.
     * The span points at the host array. An empty or null array is an
     * empty span. Copying the identity copies this pointer, not the paths.
     */
    std::span<const ProcessLineageEntry> lineage() const {
        if (identity_ == nullptr || identity_->lineage == nullptr || identity_->lineage_len == 0) {
            return {};
        }
        return {reinterpret_cast<const ProcessLineageEntry*>(identity_->lineage), identity_->lineage_len};
    }

private:
    const qcontrol_process_identity_t* identity_;
};

}  // namespace qcontrol

#endif

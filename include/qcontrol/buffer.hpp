/**
 * @file qcontrol/buffer.hpp
 * @brief Read-only and mutable views of a host buffer.
 *
 * Inspection does not allocate a second copy. Edits go through the C buffer
 * operations the host installed on the buffer, and they use the size those
 * operations report.
 */
#ifndef QCONTROL_BUFFER_HPP
#define QCONTROL_BUFFER_HPP

#include <qcontrol/buffer.h>

#include "bytes.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace qcontrol {

/**
 * Read-only view of one host buffer.
 * The pointer is valid only for the callback that received it. A copy of
 * the view is another pointer to that same host buffer, not a copy of
 * the bytes.
 */
class BufferView {
public:
    explicit BufferView(qcontrol_buffer_t* buffer) noexcept : buffer_(buffer) {}

    /** Byte count the host reports. A missing buffer reports zero. */
    std::size_t size() const { return qcontrol_buffer_len(buffer_); }

    bool empty() const { return size() == 0; }

    /**
     * The host bytes, and no further.
     * The span addresses the pointer `data` returned. It does not allocate.
     */
    std::span<const std::byte> bytes() const {
        const std::size_t count = size();
        const char* data = qcontrol_buffer_data(buffer_);
        if (data == nullptr || count == 0) {
            return {};
        }
        return {reinterpret_cast<const std::byte*>(data), count};
    }

    /** The same bytes as `bytes()`, as text. Invalid UTF-8 stays as-is. */
    std::string_view text() const {
        const auto view = bytes();
        return borrowed_text(reinterpret_cast<const char*>(view.data()), view.size());
    }

    /**
     * `text()` when those bytes are UTF-8.
     * The optional is empty for invalid UTF-8. No replacement text is made.
     */
    std::optional<std::string_view> text_utf8() const {
        const auto view = bytes();
        return borrowed_utf8(reinterpret_cast<const char*>(view.data()), view.size());
    }

    bool contains(std::string_view needle) const { return contains_bytes(needle.data(), needle.size()); }

    bool contains(std::span<const std::byte> needle) const {
        return contains_bytes(reinterpret_cast<const char*>(needle.data()), needle.size());
    }

    bool starts_with(std::string_view prefix) const {
        return starts_with_bytes(prefix.data(), prefix.size());
    }

    bool starts_with(std::span<const std::byte> prefix) const {
        return starts_with_bytes(reinterpret_cast<const char*>(prefix.data()), prefix.size());
    }

    bool ends_with(std::string_view suffix) const { return ends_with_bytes(suffix.data(), suffix.size()); }

    bool ends_with(std::span<const std::byte> suffix) const {
        return ends_with_bytes(reinterpret_cast<const char*>(suffix.data()), suffix.size());
    }

    /**
     * Index of the first match, or empty when the host does not find it.
     * The host uses `SIZE_MAX` for "not found".
     */
    std::optional<std::size_t> find(std::string_view needle) const {
        return find_bytes(needle.data(), needle.size());
    }

    std::optional<std::size_t> find(std::span<const std::byte> needle) const {
        return find_bytes(reinterpret_cast<const char*>(needle.data()), needle.size());
    }

protected:
    qcontrol_buffer_t* buffer_;

private:
    bool contains_bytes(const char* needle, std::size_t needle_len) const {
        return qcontrol_buffer_contains(buffer_, needle, needle_len) != 0;
    }

    bool starts_with_bytes(const char* prefix, std::size_t prefix_len) const {
        return qcontrol_buffer_starts_with(buffer_, prefix, prefix_len) != 0;
    }

    bool ends_with_bytes(const char* suffix, std::size_t suffix_len) const {
        return qcontrol_buffer_ends_with(buffer_, suffix, suffix_len) != 0;
    }

    std::optional<std::size_t> find_bytes(const char* needle, std::size_t needle_len) const {
        const std::size_t index = qcontrol_buffer_index_of(buffer_, needle, needle_len);
        if (index == static_cast<std::size_t>(-1)) {
            return std::nullopt;
        }
        return index;
    }
};

/**
 * Mutable view of one host buffer.
 * Mutations call the C operations on this handle. They do not write the
 * host memory themselves, and a position past the reported size is rejected
 * before the call.
 */
class Buffer : public BufferView {
public:
    explicit Buffer(qcontrol_buffer_t* buffer) noexcept : BufferView(buffer) {}

    void prepend(std::string_view bytes) { prepend_bytes(bytes.data(), bytes.size()); }

    void prepend(std::span<const std::byte> bytes) {
        prepend_bytes(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    void append(std::string_view bytes) { append_bytes(bytes.data(), bytes.size()); }

    void append(std::span<const std::byte> bytes) {
        append_bytes(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    /**
     * Insert at a byte offset.
     * `pos == size()` appends. A larger position throws and does not call
     * the host.
     */
    void insert(std::size_t pos, std::string_view bytes) { insert_bytes(pos, bytes.data(), bytes.size()); }

    void insert(std::size_t pos, std::span<const std::byte> bytes) {
        insert_bytes(pos, reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    /** True when the host replaced one occurrence. */
    bool replace(std::string_view needle, std::string_view replacement) {
        return replace_bytes(needle.data(), needle.size(), replacement.data(), replacement.size());
    }

    bool replace(std::span<const std::byte> needle, std::span<const std::byte> replacement) {
        return replace_bytes(reinterpret_cast<const char*>(needle.data()), needle.size(),
                             reinterpret_cast<const char*>(replacement.data()), replacement.size());
    }

    /** How many occurrences the host replaced. */
    std::size_t replace_all(std::string_view needle, std::string_view replacement) {
        return replace_all_bytes(needle.data(), needle.size(), replacement.data(), replacement.size());
    }

    std::size_t replace_all(std::span<const std::byte> needle, std::span<const std::byte> replacement) {
        return replace_all_bytes(reinterpret_cast<const char*>(needle.data()), needle.size(),
                                 reinterpret_cast<const char*>(replacement.data()), replacement.size());
    }

    /** True when the host removed one occurrence. */
    bool remove(std::string_view needle) { return remove_bytes(needle.data(), needle.size()); }

    bool remove(std::span<const std::byte> needle) {
        return remove_bytes(reinterpret_cast<const char*>(needle.data()), needle.size());
    }

    /** How many occurrences the host removed. */
    std::size_t remove_all(std::string_view needle) { return remove_all_bytes(needle.data(), needle.size()); }

    std::size_t remove_all(std::span<const std::byte> needle) {
        return remove_all_bytes(reinterpret_cast<const char*>(needle.data()), needle.size());
    }

    /**
     * Drop the half-open range `[start, end)`.
     * A start past end, or an end past the host size, throws before the call.
     */
    void remove_range(std::size_t start, std::size_t end) {
        if (start > end || end > size()) {
            throw std::out_of_range("buffer range is outside the host size");
        }
        qcontrol_buffer_remove_range(buffer_, start, end);
    }

    void clear() { qcontrol_buffer_clear(buffer_); }

    void assign(std::string_view bytes) { assign_bytes(bytes.data(), bytes.size()); }

    void assign(std::span<const std::byte> bytes) {
        assign_bytes(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

private:
    /**
     * Reject a position the host size does not include.
     * The size is read from the buffer operation, so the check tracks the
     * host rather than a length cached by the view.
     */
    void require_pos(std::size_t pos) const {
        if (pos > size()) {
            throw std::out_of_range("buffer position is past the host size");
        }
    }

    void prepend_bytes(const char* data, std::size_t len) { qcontrol_buffer_prepend(buffer_, data, len); }

    void append_bytes(const char* data, std::size_t len) { qcontrol_buffer_append(buffer_, data, len); }

    void insert_bytes(std::size_t pos, const char* data, std::size_t len) {
        require_pos(pos);
        qcontrol_buffer_insert_at(buffer_, pos, data, len);
    }

    bool replace_bytes(const char* needle, std::size_t needle_len, const char* replacement,
                       std::size_t replacement_len) {
        return qcontrol_buffer_replace(buffer_, needle, needle_len, replacement, replacement_len) != 0;
    }

    std::size_t replace_all_bytes(const char* needle, std::size_t needle_len, const char* replacement,
                                  std::size_t replacement_len) {
        return qcontrol_buffer_replace_all(buffer_, needle, needle_len, replacement, replacement_len);
    }

    bool remove_bytes(const char* needle, std::size_t needle_len) {
        return qcontrol_buffer_remove(buffer_, needle, needle_len) != 0;
    }

    std::size_t remove_all_bytes(const char* needle, std::size_t needle_len) {
        return qcontrol_buffer_remove_all(buffer_, needle, needle_len);
    }

    void assign_bytes(const char* data, std::size_t len) { qcontrol_buffer_set(buffer_, data, len); }
};

}  // namespace qcontrol

#endif

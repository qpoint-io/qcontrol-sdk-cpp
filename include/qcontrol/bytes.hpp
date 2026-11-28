/**
 * @file qcontrol/bytes.hpp
 * @brief Views over borrowed host bytes.
 *
 * Host strings are a pointer plus a length. They are not required to be
 * NUL-terminated or UTF-8. Helpers here expose those bytes without copying
 * them and without inventing a replacement for invalid text.
 */
#ifndef QCONTROL_BYTES_HPP
#define QCONTROL_BYTES_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace qcontrol {

/**
 * Borrow the host's exact bytes.
 * A null pointer or a zero length is an empty view. Bytes past `len`
 * are not part of the view, whether or not a NUL sits there.
 */
inline std::string_view borrowed_text(const char* data, std::size_t len) noexcept {
    if (data == nullptr || len == 0) {
        return {};
    }
    return std::string_view(data, len);
}

/**
 * True when `text` is well-formed UTF-8.
 * An empty view is well-formed. Overlong encodings, surrogates, and
 * truncated sequences are not. The check does not allocate.
 */
inline bool utf8_ok(std::string_view text) noexcept {
    const auto* cursor = reinterpret_cast<const unsigned char*>(text.data());
    const auto* end = cursor + text.size();
    while (cursor < end) {
        const unsigned char lead = *cursor;
        if (lead <= 0x7F) {
            ++cursor;
            continue;
        }

        // The lead byte selects the sequence length and the top bits
        // of the code point. A continuation or an out-of-range lead is
        // not a character.
        int extra = 0;
        std::uint32_t code = 0;
        if ((lead & 0xE0) == 0xC0) {
            extra = 1;
            code = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0) {
            extra = 2;
            code = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0 && lead <= 0xF4) {
            extra = 3;
            code = lead & 0x07;
        } else {
            return false;
        }

        ++cursor;
        if (end - cursor < extra) {
            return false;
        }
        for (int i = 0; i < extra; ++i) {
            if ((cursor[i] & 0xC0) != 0x80) {
                return false;
            }
            code = (code << 6) | (cursor[i] & 0x3F);
        }
        cursor += extra;

        // Reject the encodings that decode to a value a shorter
        // sequence, a surrogate, or a value past Unicode could hold.
        if (extra == 1 && code < 0x80) {
            return false;
        }
        if (extra == 2 && (code < 0x800 || (code >= 0xD800 && code <= 0xDFFF))) {
            return false;
        }
        if (extra == 3 && (code < 0x10000 || code > 0x10FFFF)) {
            return false;
        }
    }
    return true;
}

/**
 * Borrow the host bytes when they are UTF-8.
 * The optional is empty when the bytes are not UTF-8. It is not a
 * substitute string. Valid empty input is an empty view.
 */
inline std::optional<std::string_view> borrowed_utf8(const char* data, std::size_t len) noexcept {
    const std::string_view text = borrowed_text(data, len);
    if (!utf8_ok(text)) {
        return std::nullopt;
    }
    return text;
}

namespace detail {

/**
 * Hand a builder back as an rvalue after its lvalue overload has done the edit.
 * A named builder uses the `&` overload and stays in place. A temporary uses
 * the `&&` overload, which runs that same edit and then this cast, so the
 * chain can move into a session. The builder is not copied.
 */
template <class T>
T&& fluent_temporary(T& builder) noexcept {
    return std::move(builder);
}

}  // namespace detail

}  // namespace qcontrol

#endif

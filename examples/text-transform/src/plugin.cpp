/**
 * @file examples/text-transform/src/plugin.cpp
 * @brief Rewrite reads of .upper, .rot13, and .bracket files.
 *
 * The extension chooses the member transform stored on the read config.
 * .upper becomes uppercase, .rot13 rotates letters by 13, and .bracket wraps
 * the bytes. A trailing newline stays outside the brackets so the line the
 * process reads is the wrapped text. Lines are tagged [text_transform].
 */

#include <qcontrol/log.hpp>
#include <qcontrol/plugin.hpp>

#include <optional>
#include <string>

namespace {

qcontrol::Logger& logger() {
    static qcontrol::Logger log;
    return log;
}

/** Which rewrite a file's extension selected. */
enum class TransformMode { upper, rot13, bracket };

/**
 * Path and rewrite for one open file.
 * The transform member reads the mode from this object.
 */
struct TransformState {
    std::string path;
    TransformMode mode;
};

/** Map a path suffix to a rewrite. Empty means this file is left alone. */
std::optional<TransformMode> mode_for(std::string_view path) {
    if (path.ends_with(".upper")) {
        return TransformMode::upper;
    }
    if (path.ends_with(".rot13")) {
        return TransformMode::rot13;
    }
    if (path.ends_with(".bracket")) {
        return TransformMode::bracket;
    }
    return std::nullopt;
}

const char* mode_name(TransformMode mode) {
    switch (mode) {
    case TransformMode::upper:
        return "upper";
    case TransformMode::rot13:
        return "rot13";
    case TransformMode::bracket:
        return "bracket";
    }
    return "upper";
}

/** Replace each a-z byte with its uppercase counterpart. Other bytes stay. */
void apply_upper(qcontrol::Buffer& buffer) {
    for (unsigned char lower = 'a'; lower <= 'z'; ++lower) {
        const char from[] = {static_cast<char>(lower)};
        const char to[] = {static_cast<char>(lower - 32)};
        buffer.replace_all(std::string_view(from, 1), std::string_view(to, 1));
    }
}

/** Rotate ASCII letters by 13 positions. Everything else is copied through. */
void apply_rot13(qcontrol::Buffer& buffer) {
    const std::string_view text = buffer.text();
    std::string rotated;
    rotated.reserve(text.size());
    for (unsigned char byte : text) {
        if (byte >= 'a' && byte <= 'z') {
            rotated.push_back(static_cast<char>('a' + ((byte - 'a' + 13) % 26)));
        } else if (byte >= 'A' && byte <= 'Z') {
            rotated.push_back(static_cast<char>('A' + ((byte - 'A' + 13) % 26)));
        } else {
            rotated.push_back(static_cast<char>(byte));
        }
    }
    buffer.assign(rotated);
}

/**
 * Wrap the buffer in brackets.
 * A final newline is peeled off first and put back after the suffix, so
 * `important` followed by a newline reads back as `[[[ important ]]]`.
 */
void apply_bracket(qcontrol::Buffer& buffer) {
    const std::string_view text = buffer.text();
    const bool newline = !text.empty() && text.back() == '\n';
    if (newline) {
        buffer.remove_range(text.size() - 1, text.size());
    }
    buffer.prepend("[[[ ");
    buffer.append(" ]]]");
    if (newline) {
        buffer.append("\n");
    }
}

/**
 * Choose a rewrite from the extension and store it on the read config.
 * Files with another extension are not tracked.
 */
struct TextTransform {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[text_transform] initializing...");
        return qcontrol::ok;
    }

    void on_cleanup() { logger().write("[text_transform] cleanup complete"); }

    qcontrol::FileOpenResult on_open(const qcontrol::FileOpenEvent& event) {
        if (!event.succeeded()) {
            return qcontrol::pass;
        }
        const std::string_view path = event.path();
        const std::optional<TransformMode> mode = mode_for(path);
        if (!mode.has_value()) {
            return qcontrol::pass;
        }
        logger().write("[text_transform] filtering " + std::string(path) + " with mode " + mode_name(*mode));
        return qcontrol::FileOpenResult::session(
            qcontrol::FileSession::build()
                .state(TransformState{std::string(path), *mode})
                .read(qcontrol::FileRwConfig{}.transform(&TextTransform::on_read_transform)));
    }

    qcontrol::FileAction on_read_transform(TransformState& state, const qcontrol::FileContext&,
                                          qcontrol::Buffer& buffer) {
        if (buffer.empty()) {
            return qcontrol::pass;
        }
        switch (state.mode) {
        case TransformMode::upper:
            apply_upper(buffer);
            break;
        case TransformMode::rot13:
            apply_rot13(buffer);
            break;
        case TransformMode::bracket:
            apply_bracket(buffer);
            break;
        }
        return qcontrol::pass;
    }

    void on_close(TransformState& state, const qcontrol::FileCloseEvent&) {
        logger().write("[text_transform] closed: " + state.path);
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<TextTransform>("text_transform")
                    .on_init(&TextTransform::on_init)
                    .on_cleanup(&TextTransform::on_cleanup)
                    .on_file_open(&TextTransform::on_open)
                    .on_file_close(&TextTransform::on_close));

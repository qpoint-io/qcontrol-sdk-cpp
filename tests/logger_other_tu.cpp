/**
 * @file tests/logger_other_tu.cpp
 * @brief A second translation unit that writes through `Logger`.
 *
 * The reentrancy flag has to be the same object here and in the test
 * file. If each translation unit had its own flag, a write from this
 * file would append while the test file believed logging was in progress.
 */

#include <qcontrol/log.hpp>

#include <string_view>

void write_from_other_tu(qcontrol::Logger& logger, std::string_view line) { logger.write(line); }

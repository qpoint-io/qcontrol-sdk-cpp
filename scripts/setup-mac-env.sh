#!/usr/bin/env bash
# Install or check the tools required to configure, build, test, and run the
# qcontrol C++ SDK examples on macOS. Xcode Command Line Tools supply the
# C++20 compiler, the C compiler, and <sys/types.h>. This script does not
# install Rust, Zig, or Frida.
#
# Usage:
#   ./scripts/setup-mac-env.sh
#   ./scripts/setup-mac-env.sh --verify-only

set -euo pipefail

VERIFY_ONLY=0
if [ "${1:-}" = "--verify-only" ]; then
    VERIFY_ONLY=1
elif [ $# -ne 0 ]; then
    echo "usage: setup-mac-env.sh [--verify-only]" >&2
    exit 2
fi

missing=0

# xcode-select -p fails when the command line tools are absent. Those tools
# are what provide clang, libc++, and the macOS SDK headers.
if ! xcode-select -p >/dev/null 2>&1; then
    echo "missing: Xcode Command Line Tools" >&2
    missing=1
fi

for cmd in cmake python3 curl; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "missing: $cmd" >&2
        missing=1
    fi
done

if [ "$VERIFY_ONLY" -eq 1 ]; then
    if [ "$missing" -ne 0 ]; then
        exit 1
    fi
    echo "macOS C++ SDK toolchain is present"
    exit 0
fi

if [ "$missing" -eq 0 ]; then
    echo "macOS C++ SDK toolchain is present"
    exit 0
fi

if ! xcode-select -p >/dev/null 2>&1; then
    xcode-select --install
    echo "error: finish the Xcode Command Line Tools install, then rerun this script" >&2
    exit 1
fi

if ! command -v brew >/dev/null 2>&1; then
    echo "error: Homebrew is required to install CMake, Python 3, or curl" >&2
    exit 1
fi

if ! command -v cmake >/dev/null 2>&1; then
    brew install cmake
fi
if ! command -v python3 >/dev/null 2>&1; then
    brew install python
fi
if ! command -v curl >/dev/null 2>&1; then
    brew install curl
fi

exec "$0" --verify-only

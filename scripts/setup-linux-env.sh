#!/usr/bin/env bash
# Install or check the packages required to configure, build, test, and run
# the qcontrol C++ SDK examples. This script does not install Rust, Zig, or
# Frida. Those belong to the rest of the qcontrol tree, not to this SDK.
#
# Usage:
#   ./scripts/setup-linux-env.sh
#   ./scripts/setup-linux-env.sh --verify-only

set -euo pipefail

VERIFY_ONLY=0
if [ "${1:-}" = "--verify-only" ]; then
    VERIFY_ONLY=1
elif [ $# -ne 0 ]; then
    echo "usage: setup-linux-env.sh [--verify-only]" >&2
    exit 2
fi

missing=0

# A C++20 compiler is the bar. GCC 10 and Clang 10 are the first releases
# this SDK treats as new enough. Either one is sufficient.
have_cxx=0
if command -v g++ >/dev/null 2>&1; then
    major=$(g++ -dumpversion | cut -d. -f1)
    if [ "$major" -ge 10 ]; then
        have_cxx=1
    fi
fi
if [ "$have_cxx" -eq 0 ] && command -v clang++ >/dev/null 2>&1; then
    major=$(clang++ --version | sed -n 's/.*version \([0-9][0-9]*\).*/\1/p' | head -n1)
    if [ -n "$major" ] && [ "$major" -ge 10 ]; then
        have_cxx=1
    fi
fi
if [ "$have_cxx" -eq 0 ]; then
    echo "missing: GCC 10+ or Clang 10+" >&2
    missing=1
fi

# The netstat fixture is compiled as C, so a C driver is required beside
# the C++ compiler. On Debian that arrives with build-essential.
if ! command -v cc >/dev/null 2>&1 && ! command -v gcc >/dev/null 2>&1; then
    echo "missing: a C compiler (cc or gcc)" >&2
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
    echo "linux C++ SDK toolchain is present"
    exit 0
fi

if [ "$missing" -eq 0 ]; then
    echo "linux C++ SDK toolchain is present"
    exit 0
fi

if command -v apt-get >/dev/null 2>&1; then
    sudo apt-get update
    sudo apt-get install -y build-essential cmake python3 curl
elif command -v pacman >/dev/null 2>&1; then
    sudo pacman -S --needed --noconfirm base-devel cmake python curl
else
    echo "error: install GCC 10+ or Clang 10+, a C compiler, CMake, Python 3, and curl" >&2
    exit 1
fi

exec "$0" --verify-only

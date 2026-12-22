#!/usr/bin/env bash
set -euo pipefail

BUILD_DIR="${1:-build}"

echo "================================"
echo " Formatting C++ source files"
echo "================================"

find . \
    -type d \( -name build -o -name .git \) -prune -o \
    -type f \( \
        -name '*.cpp' -o \
        -name '*.hpp' -o \
        -name '*.h' -o \
        -name '*.cc' -o \
        -name '*.cxx' -o \
        -name '*.hh' \
    \) -exec clang-format-23 -i {} +

echo "Formatting complete!"

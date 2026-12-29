#!/bin/bash
# Builds and runs the tests of the shared engine. Arguments: only tests whose name contains this text.
set -euo pipefail
cd "$(dirname "$0")/../packages/core"; out=../../.build/core; mkdir -p "$out"
clang -O2 -c vendor/monocypher/monocypher.c -o "$out/monocypher.o"
clang++ -std=c++20 -O2 -Wall -Wextra -Iinclude src/*.cpp tests/*.cpp ../../app/Windows/Native/tests/echo_test.cpp "$out/monocypher.o" -framework CoreFoundation -framework SystemConfiguration -o "$out/tests"
"$out/tests" "$@"

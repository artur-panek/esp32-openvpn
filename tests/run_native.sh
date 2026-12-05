#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build_dir="$(mktemp -d)"
trap 'rm -rf "$build_dir"' EXIT HUP INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread \
    -Itests/native/stubs -Isrc \
    tests/native/tcp_client_test.cpp \
    src/ESP32OpenVPNClient.cpp src/detail/TcpControl.cpp \
    -o "$build_dir/tcp-client-test"
"$build_dir/tcp-client-test"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -Isrc \
    tests/native/time_gate_test.cpp src/detail/time_gate.cpp \
    -o "$build_dir/time-gate-test"
"$build_dir/time-gate-test"

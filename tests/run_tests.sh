#!/bin/sh
# Builds and runs the host-side service tests against fake CUPS/sudo tools.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${TMPDIR:-/tmp}/printbridge-tests
rm -rf "$OUT" && mkdir -p "$OUT/state"
g++ -std=c++17 -Wall -Wextra -O1 -I"$ROOT/src/platform" \
    "$ROOT/tests/service_tests.cpp" \
    "$ROOT/src/platform/process.cpp" "$ROOT/src/platform/cups_client.cpp" \
    "$ROOT/src/platform/print_controller.cpp" "$ROOT/src/platform/web_server.cpp" \
    "$ROOT/src/platform/web_ui.cpp" -lpthread -o "$OUT/service_tests"
PATH="$ROOT/tests/fakebin:$PATH" PB_FAKE_STATE="$OUT/state" "$OUT/service_tests"

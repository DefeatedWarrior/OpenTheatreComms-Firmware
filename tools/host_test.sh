#!/bin/sh
# Build and run every unit test that runs on the Mac (no boards, no ESP-IDF needed): the C
# libraries, and the Go server if Go is installed.
# Usage: tools/host_test.sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
build="$root/build/host"

for dir in common components/otc_drivers components/otc_audio components/otc_settings components/otc_ui; do
    echo "== $dir"
    cmake -S "$root/$dir" -B "$build/$dir" -G Ninja -DCMAKE_BUILD_TYPE=Debug >/dev/null
    cmake --build "$build/$dir"
    ctest --test-dir "$build/$dir" --output-on-failure
done

# The Go server, checked against the same vectors the C code writes.
if command -v go >/dev/null 2>&1; then
    echo "== server"
    (cd "$root/server" && go vet ./... && go test ./...)
else
    echo "== server: skipped (Go is not installed)"
fi

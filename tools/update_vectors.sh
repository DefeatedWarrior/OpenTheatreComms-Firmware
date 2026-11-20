#!/bin/sh
# Rewrite the test vectors shared by the C code and the Go server from what the C code
# produces now. Run this after changing the protocol or the mixer on purpose, look at the
# diff, and commit it with the change. Then run the Go tests: they must agree.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
build="$root/build/host"
for dir in common components/otc_audio; do
    cmake -S "$root/$dir" -B "$build/$dir" -G Ninja -DCMAKE_BUILD_TYPE=Debug >/dev/null
done
cmake --build "$build/common" --target gen_vectors >/dev/null
cmake --build "$build/components/otc_audio" --target gen_mix_vectors >/dev/null
mkdir -p "$root/common/testdata" "$root/components/otc_audio/testdata"
"$build/common/gen_vectors" "$root/common/testdata/vectors.txt"
"$build/components/otc_audio/gen_mix_vectors" "$root/components/otc_audio/testdata/mix_vectors.txt"
wc -l "$root/common/testdata/vectors.txt" "$root/components/otc_audio/testdata/mix_vectors.txt"

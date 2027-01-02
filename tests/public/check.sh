#!/usr/bin/env bash
set -eu
cmake --install build --component sources --prefix "$PWD/build-sdk"
for mode in core zip sqlite both; do
  dir="build-contract-$mode"
  if [[ "$mode" == both ]]; then
    mkdir -p "$dir"
    node tests/public/readme.mjs "$dir"
  fi
  cmake -S tests/public -B "$dir" -DHISTORY_PREFIX="$PWD/build-sdk/share/history.cpp" -DMODE="$mode" -DCMAKE_BUILD_TYPE=Release
  cmake --build "$dir" --parallel 3
  if [[ "$mode" != both ]]; then (cd "$dir" && ./native_api); fi
done
for name in open save; do
  if cmake --build "$dir" --target "no_$name" >"$dir/$name.log" 2>&1; then
    echo "Unexpected high-level history::$name"
    exit 1
  fi
  grep -E "(error:.*$name|error:.*REMOVED)" "$dir/$name.log"
done
(cd "$dir" && ./readme && ./readme && ./stream_api)
node package/build.mjs build-w
node tests/public/packed.mjs build-w "$dir/native_api"

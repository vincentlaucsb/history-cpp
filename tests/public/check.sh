#!/usr/bin/env bash
set -eu
export HISTORY_HOME="$PWD/build-contract/state"
cmake -S tests/public -B build-contract -DCMAKE_BUILD_TYPE=Release
cmake --build build-contract --parallel 3
(cd build-contract && ./native_api)
node package/build.mjs build-w
npm install --prefix tests/public --no-save --package-lock=false "$PWD/build-w/package" typescript@5.9.3 @types/node@24
tests/public/node_modules/.bin/tsc --strict --noEmit --allowImportingTsExtensions --module nodenext --target es2022 tests/public/consumer.ts
(cd build-contract && node ../tests/public/consumer.ts && node ../tests/public/package.mjs >fault.log)
python3 tests/public/unzip.py "$(sed -n 's/^independent check //p' build-contract/fault.log)"
node tests/public/browser.mjs build-w/package
(cd build-contract && ./native_api)

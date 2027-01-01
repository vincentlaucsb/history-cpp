<h1 align="center">
  <img src="docs/history.svg" alt="history.cpp" width="360">
</h1>

Local byte-exact snapshots for C++23. Each document has an ordered history in a caller-provided store. Recovery returns owned bytes. The host decides whether to write them.

## Quick start

Use CMake 3.25+ and a C++23 compiler with `std::expected`. From a developer shell, run

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DHISTORY_SQLITE=ON -DHISTORY_ZSTD=ON -DHISTORY_FILESYSTEM=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Use `add_subdirectory` and link `history::core` for logical IDs. The three switches above add `history::sqlite`, `history::zstd` and `history::filesystem`. They default off. [The checked example](examples/basic.cpp) uses memory and blocks only on native inline completion. Build that consumer separately with `cmake -S examples/consumer -B build-min && cmake --build build-min --config Release`.

```cpp
#include <history/history.hpp>
history::Task<history::Bytes> recover(history::Store store, history::Bytes input) {
  auto doc = co_await history::open_document(store, "workouts");
  if (!doc) co_return std::unexpected(doc.error());
  auto saved = co_await doc->commit(std::move(input));
  if (!saved) co_return std::unexpected(saved.error());
  co_return co_await doc->restore(saved->id);
}
```

For persistent storage, check the result of `history::sqlite_store("local.db")` and pass the returned store and optionally `history::zstd()` to `open_document`. For path tracking use `co_await history::open_file(store, path, {history::zstd()})`. Inspect the decision and optional `document`. A review has no writable document. Both entry points return the same Document operations. Opening a path records the binding only. Commit the initial observation explicitly.

A missing store, an empty history, a missing file and a missing revision are distinct. `histories(store)` enumerates metadata even after source deletion. Reopen by the returned ID, including for file-backed histories. Explicit identical saves each append. `retain_last(0)` removes all revisions while keeping the ID and sequence high-water mark. Pruning is irreversible. Back up important data separately.

Read [storage and recovery](docs/contract.md), [measurements](docs/measurements.md), [WASM instructions](wasm/README.md), [dependency notices](NOTICE.md) and [validation status](PROGRESS.md). This is a development format with no migration guarantee.

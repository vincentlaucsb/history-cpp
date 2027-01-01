<h1 align="center">
  <img src="docs/history.svg" alt="history.cpp" width="360">
</h1>

Local byte-exact snapshots for C++23. Each document has an ordered history in a caller-provided store. Recovery returns owned bytes. The host decides whether to write them.

## Save a file

Use the full native configuration below plus `-DHISTORY_ZIP=ON` for all four alternatives. Link `history::filesystem`, `history::sqlite`, `history::zstd` and `history::zip`. Include `<history/history.hpp>` in a C++23 coroutine returning `history::Task<void>`. Each scope is independent. Supply `history::Bytes contents` and your own warning reporter. A successful save with a warning needs review before retrying.

```cpp
{
auto doc = co_await history::open("workouts.csv");
if (!doc) co_return std::unexpected(doc.error());
auto result = co_await doc->save(contents);
if (!result) co_return std::unexpected(result.error());
if (result->attention) report_history_warning(*result->attention);

}
{
auto result = co_await history::save("workouts.csv", contents);
if (!result) co_return std::unexpected(result.error());
if (result->attention) report_history_warning(*result->attention);

}
{
auto doc = co_await history::open("workouts.csv", {
    .storage = history::zip(),
    .retention = history::keep_last(30),
    .track_renames = false,
    .deduplicate = true
});
if (!doc) co_return std::unexpected(doc.error());
auto result = co_await doc->save(contents);
if (!result) co_return std::unexpected(result.error());
if (result->attention) report_history_warning(*result->attention);

}
{
history::Context context({
    .storage = history::sqlite("history.db"),
    .codec = history::zstd(),
    .retention = history::keep_last(100)
});
auto doc = co_await context.open("expenses.csv");
if (!doc) co_return std::unexpected(doc.error());
auto result = co_await doc->save(contents);
if (!result) co_return std::unexpected(result.error());
if (result->attention) report_history_warning(*result->attention);
if (!(co_await context.save("expenses.csv", contents))) co_return std::unexpected(history::Error::storage);
if (!(co_await context.update("expenses.csv", [](const auto&) { return history::Bytes("updated"); }))) co_return std::unexpected(history::Error::storage);
}
co_return history::Result<void>{};
```

For JavaScript and TypeScript, [build the offline package](docs/portable.md) and supply a filesystem adapter. The [disk fixture](tests/public/disk.ts) shows the minimal host. Choose one of save, update or bound save for an edit. Await each Promise and handle rejections. Check the returned outcome for an optional attention message. A missing file passes undefined to update.

```ts
import {HistoryContext, ZipStorage, keepLast} from 'history-cpp';
import {adapter as obsidianAdapter} from './disk.ts';
const path = 'Workouts/2027-01.csv', contents = 'weight\r\n185', workout = '1850';
function appendWorkout(s:string|undefined,w:string){return (s??'')+'\r\n'+w;}
const history = new HistoryContext({
    filesystem: obsidianAdapter,
    storage: new ZipStorage(),
    retention: keepLast(30),
    trackRenames: false
});

await history.save(path, contents);

await history.update(path, contents => {
    return appendWorkout(contents, workout);
});

const doc = await history.open(path);
await doc.save(contents);
await history.dispose();
```

Read [storage guarantees, manual extraction and recovery](docs/portable.md) before integrating. These tests run against real consumers.

| Operation | Acceptance test | Local result |
| --- | --- | --- |
| Native open and bound save | [native.cpp](tests/public/native.cpp) scope 1 | Pass |
| Native one-shot save | Same fixture, scope 2 | Pass |
| ZIP options and retention | Same fixture, scope 3 and [save.cpp](tests/save.cpp) | Pass |
| SQLite/Zstd context, save and update | Same fixture, scope 4 | Pass |
| JS save, synchronous update and bound save | [consumer.ts](tests/public/consumer.ts) | Type-check and runtime pass |
| Worker reopen, failure recovery, independent extraction | [Node](tests/public/package.mjs), [browser](tests/public/browser.mjs), [Python](tests/public/unzip.py) | Pass |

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

For persistent storage, check the result of `history::sqlite_store("local.db")` and pass the returned store and optionally `history::zstd()` to `open_document`. For path tracking use `co_await history::open_file(store, path, {history::zstd()})`. Inspect the decision and optional `document`. A review has no writable document. Both entry points return the same Document operations. The low-level open_file call records the binding only. Commit the initial observation explicitly.

A missing store, an empty history, a missing file and a missing revision are distinct. `histories(store)` enumerates metadata even after source deletion. Reopen by the returned ID, including for file-backed histories. Explicit identical low-level commits each append. `retain_last(0)` removes all revisions while keeping the ID and sequence high-water mark. Pruning is irreversible. Back up important data separately.

Read [storage and recovery](docs/contract.md), [measurements](docs/measurements.md), [WASM instructions](wasm/README.md), [dependency notices](NOTICE.md) and [validation status](PROGRESS.md). This is a development format with no migration guarantee.

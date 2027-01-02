<h1 align="center"><img src="docs/history.svg" alt="history.cpp" width="360"></h1>

Save a file and keep its last 30 revisions. In a C++23 coroutine with `<history/history.hpp>` and your file bytes in `contents`, start with ZIP.

```cpp
auto ctx = history::Context::ZipStorage();
co_await ctx.save("workouts.csv", contents);
```

For a SQLite catalog with Zstandard compression, change the factory.

```cpp
auto ctx = history::Context::SqliteStorage();
co_await ctx.save("workouts.csv", contents);
```

| Working file | ZIP | SQLite |
| --- | --- | --- |
| Documents/workouts.csv | Documents/.history/workouts.csv.zip | Documents/.history/history.db |
| Documents/expenses.csv | Documents/.history/expenses.csv.zip | Documents/.history/history.db |
| Documents/expenses.json | Documents/.history/expenses.json.zip | Documents/.history/history.db |
| Projects/cabinet.csv | Projects/.history/cabinet.csv.zip | Projects/.history/history.db |

One context can save files in many directories. ZIP stores independent DEFLATE members. SQLite shares a catalog among files in one directory and follows verified renames within it. Both skip identical saves. Switching factories changes future placement. See [migration](docs/migration.md) before switching an existing project.

## Keep a document open

These short examples omit some error checks. A bound save checks the source again before publishing. Read an earlier version without writing anything.

```cpp
auto ctx = history::Context::SqliteStorage();
auto document = co_await ctx.open("workouts.csv");
if (!document) co_return std::unexpected(document.error());
auto result = co_await document->save(contents);
if (!result) co_return std::unexpected(result.error());
auto revisions = co_await document->list();
auto previous = co_await document->restore(id);
```

Use a revision ID from the list. Only an explicit `document->restore(id, true)` writes the selected bytes back. Retain at least two versions to undo a restore.

## Read a working file or revision

Native open records identity and metadata. Call `co_await file->capture()` to record a recovery point immediately. Without it, the first destructive save preserves the predecessor still on disk. Metadata alone can miss same-size edits with preserved timestamps. A complete, stable current read strengthens the baseline.

Use `read` for a whole value or `stream` for forward-only access. Here `id` comes from the revision list and `consume` processes one CSV row.

```cpp
auto ctx = history::Context::SqliteStorage();
history::Result<history::File> file = co_await ctx.open("trades.csv");
if (!file) co_return std::unexpected(file.error());

history::Result<history::Bytes> current = co_await file->read();
history::Result<history::Bytes> previous = co_await file->read(id);
if (!current || !previous)
  co_return std::unexpected(!current ? current.error() : previous.error());

history::Result<history::InputStream> input = co_await file->stream(id);
if (!input) co_return std::unexpected(input.error());
{
  csv::CSVReader reader(*input);
  for (auto& row : reader) {
    consume(row);
  }
}
if (auto error = input->error()) co_return std::unexpected(*error);
```

For the current file use `auto input = co_await file->stream();`. With a logical history alone use `co_await doc.stream(id)`. Keep the stream alive until the parser and its workers finish. After setup, reads block on the calling thread. A prefix leaves the tail unchecked. Require `input->validated()` for full validation. See [streaming and capture](docs/portable.md) for costs and error handling.

## Customize storage

```cpp
auto ctx = history::Context::ZipStorage({
    .retention = history::keep_last(100)
});
```

```cpp
auto ctx = history::Context::ZipStorage({
    .directory = ".history",
    .retention = history::keep_last(30),
    .track_renames = false
});
```

```cpp
auto ctx = history::Context::SqliteStorage({
    .database = "history.db",
    .codec = history::zstd(),
    .retention = history::keep_last(100)
});
```

A relative ZIP directory is under each file's parent. An explicit relative database belongs to the working directory at context creation. Absolute locations are used directly. Use unique filenames with a shared absolute ZIP directory. A SQLite context can disable rename detection with `.track_renames = false`.

## Node and host adapters

```ts
import { save } from "@revision-history/zip";

await save("workouts.csv", contents);
```

Switch the import to `@revision-history/sqlite` for SQLite. These development packages install from local tarballs. See [ZIP](package/zip/README.md) and [SQLite](package/sqlite/README.md).

## Complete native example

```cpp
#include <history/history.hpp>
#include <async/awaitable_get.h>
#include <iostream>

history::Task<void> record(history::Bytes contents) {
  auto ctx = history::Context::ZipStorage();
  auto result = co_await ctx.save("workouts.csv", contents);
  if (!result) co_return std::unexpected(result.error());
  if (result->attention)
    std::cerr << "Saved. Inspect history before continuing.\n";
  else
    std::cout << (result->saved ? "Saved\n" : "Unchanged\n");
  co_return history::Result<void>{};
}

int main() {
  auto result = async::awaitable_get(record("weight\r\n185\r\n"));
  if (result) return 0;
  std::cerr << "Check the file before retrying. Error " << int(result.error()) << '\n';
  return 1;
}
```

Use CMake 3.25+ with C++23. Set the options before adding this project. For ZIP enable `HISTORY_ZIP` and link `history::zip`. For SQLite enable `HISTORY_FILESYSTEM`, `HISTORY_SQLITE` and `HISTORY_ZSTD`, and link `history::filesystem`, `history::sqlite` and `history::zstd`. Core-only builds keep `history::core`, custom stores and codecs, `open_document`, and manual commits. Manual identical commits remain distinct.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DHISTORY_ZIP=ON -DHISTORY_FILESYSTEM=ON -DHISTORY_SQLITE=ON -DHISTORY_ZSTD=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake --install build --component sources --prefix sdk
```

Include `sdk/share/history.cpp/history.cmake` to use the installed source SDK. Its dependencies are pinned and fetched at configure time unless supplied by the host.

## Recovery and privacy

The working file and history commit separately. Never repeat an edit just because history reports a warning. Preserve the working file and sidecars before manual recovery. ZIP members can be extracted with a standard reader. Close all SQLite users before copying a catalog with its sidecars. A dot prefix does not exclude files from sync. Revisions can contain sensitive deleted text. Keep a separate off-device backup.

Read [storage, conflicts and recovery](docs/portable.md), [the low-level contract](docs/contract.md), [measurements](docs/measurements.md), [dependency notices](NOTICE.md) and [the development checklist](docs/context-checklist.md).

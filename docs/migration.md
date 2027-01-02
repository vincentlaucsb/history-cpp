# Context API migration

## Native open and recovery points

Opening a file no longer snapshots its bytes. Call `co_await file.capture()` after binding when you need the on-disk version to survive a later external edit. Check its result. A normal save preserves the predecessor on disk. A read does not add a revision. Existing SQLite, ZIP and npm data require no format conversion.

## Calls

Replace `history::open(path)` or `history::save(path, bytes)` with a synchronous `auto ctx = history::Context::SqliteStorage();` followed by `co_await ctx.open(path)` or `co_await ctx.save(path, bytes)`. Use `history::Context::ZipStorage()` for ZIP. No default native context is available. Low-level stores, document commits and pruning remain separate.

Replace the old `import { HistoryContext, ZipStorage } from 'history-cpp'` and `new HistoryContext({ filesystem, storage: new ZipStorage() })` with `import { Context } from '@revision-history/zip'` and `new Context({ filesystem })`. Node may omit the adapter. Passing a revision ID alone reads bytes. Only explicit confirmation writes a working file.

## Recover existing data before changing placement

Switching the factory or import does not transfer revisions. Stop writers, take a backup, and keep originals until recovery has been verified. Archives and databases are never automatically combined. No global directory scan runs.

* Older native SQLite builds used HISTORY_HOME/history.db, %LOCALAPPDATA%/history.cpp/history.db, $XDG_STATE_HOME/history.cpp/history.db or ~/.local/state/history.cpp/history.db. Locate the actual database with all sidecars, close writers and work on a SQLite backup. Open that copy with `Context::SqliteStorage({.database = copyPath, .retention = history::keep_last(1000)})`. Increase retention to cover the existing history or inspect it first with `sqlite_store(copyPath, false)` and `histories(store)`. Use the old absolute document path or a low-level Document and its original ID. csvzall retains CSVZALL_HISTORY_DIR/revisions.sqlite for explicitly configured workspaces.
* An old sibling ZIP for a.csv was .history/a.zip. The old shared-root layout mirrored the source path and replaced the extension. Verify the manifest, source extension, member contents and correct document before copying the archive to an empty .history/a.csv.zip location. Never guess when stems collide. Node can call `await ctx.importArchive("a.csv", ".history/a.zip", true)` to validate and copy. Inspect staged candidates separately before migrating. Rep Journal uses a verified copy from .history/Workouts/YYYY-MM.zip to Workouts/.history/YYYY-MM.csv.zip and keeps the original.
* Copying a tree preserves the ZIP layout. SQLite stores normalized path bindings. After moving the database and files, inspect old metadata before opening new paths. On a separate copy use `history::relink(store, id, previousPath, observation)` with a fresh `observe_file` result, or `await ctx.relink(previousPath, path, true)` in the SQLite package. Never infer a move from matching names alone. A different automatic directory has its own catalog. For cross-directory moves use an explicit shared database or point to the original catalog copy.
* The earlier IndexedDB demo is separate. Export its bytes explicitly before importing them as new versions. There is no automatic replay or fallback.

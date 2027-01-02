# @revision-history/sqlite

```ts
import { save } from "@revision-history/sqlite";

await save("workouts.csv", contents);
```

Supply a string or Uint8Array. This development build is unpublished. Install the local tarball with `npm install ./revision-history-sqlite-0.1.0.tgz`. Node 22.18+ uses the local filesystem. The worker and WASM ship inside the package and run offline.

Each parent directory gets `.history/history.db` with separate document IDs and Zstandard compression. An explicit `database` is absolute or relative to the Node working directory at context creation. The worker reads a complete SQLite image and publishes a verified replacement. Close native connections and checkpoint pending journals before switching runtimes. Large catalogs need memory for multiple copies. Node can follow verified same-catalog file moves. Adapters use stable paths.

## Read a revision

```ts
import { open } from "@revision-history/sqlite";

const doc = await open("workouts.csv");
await doc.save(contents);

const revisions = await doc.list();
const previous = await doc.restore(revisions[0].id);
```

Both `restore(id)` and `read(id)` return bytes without writing. After checking the preview, explicitly call `doc.restore(id, true)` to write it back. The current bytes are protected first. Retain at least two versions to reverse a restore.

## Configure a context

```ts
import { Context, keepLast } from "@revision-history/sqlite";

const ctx = new Context({
    retention: keepLast(100),
    trackRenames: false
});

await ctx.save("workouts.csv", contents);
```

## Restricted hosts

In a browser or mobile host provide an asynchronous adapter with read, write, rename and remove. Use normalized relative paths. Only undefined means missing. Provide lock, create and conditional replace to coordinate writers safely. The host must permit Blob workers and WebAssembly. There is no IndexedDB fallback.

```ts
const history = new Context({
    filesystem: obsidianAdapter,
    retention: keepLast(30),
    trackRenames: false
});

await history.update(path, contents =>
    appendWorkout(contents, workout)
);
```

The synchronous transform receives text or undefined and runs at most once. Use `{ binary: true }` for arbitrary bytes. A context you own can be released with `await history.dispose()`. Default saves skip unchanged bytes and keep 30 revisions. Check the returned `saved` and `attention` fields. Inspect disk before retrying a rejected or uncertain write. Never replay an append on a history warning.

Stop writers and copy the working file and all sidecars before recovery. Keep the prior database and use a separate copy for inspection. After moving a catalog, `ctx.relink(previous, path, true)` explicitly rebinds an unoccupied path in the selected database. Use `ctx.inspect(path)` and `ctx.recover(path, source, true)` to review and select a candidate. Recovery of the history and restore of the working file are separate. The history folder contains private data and may sync despite the leading dot. Keep separate backups.

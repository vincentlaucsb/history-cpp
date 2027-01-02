# File saves and portable archives

A native bound file retains the resolved identity, path and observed metadata. Defaults use a .history directory inside the source parent. ZIP preserves the filename and appends .zip. SQLite shares history.db in that directory. The default retention is 30. Back up longer histories before opening them. See [migration](migration.md) for earlier locations.

## Working files

Native `Context::open` binds a file without recording a revision. It distinguishes a missing file from a present empty one and can bind a path larger than the 512 MiB eager read limit. A fresh SQLite binding can initialize its store and register a document. An ordinary known path needs only metadata. A plausible move can require reading both paths and a historical head for byte-level proof. Ambiguous moves require review. The JS adapters retain their eager opening behavior.

For an immediate recovery point, check the result of `co_await file.capture()`. A host that already called `observe_file` can pass that observation to `file.capture(observation)` for checked reuse. Capture and save read the live predecessor, deduplicate, and reconcile external or pending changes. Bytes overwritten before observation are unrecoverable. An open handle rejects detected external changes before saving. Reopen after a conflict to inspect the new state. Metadata checks use identity, size, write time and available change time. Metadata alone may miss in-place edits. A successful full current read, verified stream pass or capture also pins a content fingerprint for subsequent checks. A partial large read cannot establish a strong baseline. Use a checked read before editing when same-size changes with preserved timestamps matter.

The synchronous compatibility method `baseline()` materializes the current value on first demand under the same checks, can throw a `history::Error`, and returns an empty optional only for a missing source. Use `read()` for result-based error handling. An explicit update materializes its input before calling the transform.

A missing file receives no blank placeholder. Automatic identical saves skip publication. Deliberate Document::commit calls still append. Bound saves check bytes and native identity again. Use update for a dependent edit. A one-shot save cannot tell what the caller saw before calling it. A transform runs synchronously once. Returning undefined in JS declines an edit. Returning an empty optional in C++ reports Error::declined. Text input must be UTF-8. The host decoder preserves a BOM and rejects invalid sequences. For arbitrary bytes use Uint8Array and update with {binary:true}.

Native binding and save operations run inline on the caller’s worker with process-wide serialization. Reading an established stream does not hold that lock. A StagedFile plus Write.publish lets an editor reuse its own sibling and atomic replacement. The library reads the proposed file once into memory and rechecks it in chunks. Native built-in publish uses a temporary sibling and exclusive hard-link creation for a new file. The destination volume must support that primitive. Native strict mode fails closed because another process can race an ordinary rename. A working CSV and a history catalog have separate commit points.

SQLite stores a pending revision before replacement. On the next explicit capture or save, a byte-matching pending head at a verified binding becomes an observed external version. Other pending entries remain distinguishable. Ambiguous replacements or moves can require manual relinking. Never replay an edit on a warning. A success with attention means that the working file was published but history needs inspection. For an uncertain error, inspect the document and candidates before retrying. Cancellation before replacement stops the edit. Once publication has succeeded, bookkeeping proceeds even if the signal changes.

## Native reads

| Operation | Working path | Stored revision |
| --- | --- | --- |
| Materialize | `file.read()` | `file.read(id)` or `file.restore(id)` |
| Stream | `file.stream()` | `file.stream(id)` or `doc.stream(id)` |

Await each result and check errors. Revision IDs never fall back to disk. A detached document can still read its own history. Only confirmed `file.restore(id, true)` publishes the verified revision. It rechecks the binding before replacement.

Each movable `InputStream` owns its source and can outlive its context or file. Use one consumer per stream, with separate streams for concurrent readers. Once obtained, this forward-only binary istream blocks during refills. Seek and tell are unsupported. Clear a failed seek before resuming. The 64 KiB buffer permits limited putback. `peek_bytes()` copies the next buffered bytes without advancing, useful for dialect detection. Keep the stream stationary until a borrowing parser and its workers finish.

Setup errors travel in the awaited result. Check `input.error()` after any parser or direct buffer access. Failure also sets badbit. Check `input.validated()` for a complete pass including size and available integrity checks. Only a consumed, verified stream reports completion. Drain an empty input to EOF too. Destruction releases resources without reading the tail. For explicit full verification use a checked eager read or drain the stream and require validation. A complete working read checks the original metadata and fingerprints the bytes in the same pass. POSIX uses an open descriptor. Windows releases handles between refills so another writer can replace a file. Each reopened handle is checked for identity and metadata changes. Detected mutations produce errors. These checks cannot guarantee isolation from undetectable in-place changes.

SQLite reads bounded ranges through incremental BLOB handles and checks the catalog generation on refills. A concurrent mutation can cause a conflict. Already buffered bytes remain from the original revision. A reference-compressed Zstd frame requires its entire verified first revision at setup plus a decoder window, potentially as large as the document. Choose `zstd(false)` for independent future revisions. ZIP reads the directory and manifest by offset and incrementally inflates the chosen member. Catalog and directory work can grow with revision count. Captures, staged writes and archive verification can still materialize whole files.

## ZIP model

Enable HISTORY_ZIP and link history::zip. Each ZIP has its own generation. There is no cross-document transaction. Automatic rename following is unsupported. Rep Journal uses Workouts/.history/2027-01.csv.zip. Preserve archives separately before renaming a month.

The first line of manifest.tsv gives the format, generation and extension. The remaining table records increasing stable IDs, UTC milliseconds, origin, original byte length, CRC32 and XXH3-128. Each revisions/000001.csv member is independently deflated. Unusable extensions become .bin. No password or encryption is applied. Integrity checks detect damage, not malicious substitution. Keep private archives out of public shares. Limits are 4,096 retained members, 128 MiB per file and archive, and 1 MiB of manifest. Leave enough RAM for whole images and copies. Listing checks headers and the manifest. Verification checks every payload. Pruning copies retained compressed members with miniz and drops old members. A .bak file may retain older data after pruning.

## Host capabilities and recovery

JS needs asynchronous read, write, rename and remove. Only undefined indicates absence. Implement create for exclusive creation, replace for conditional replacement, and lock to serialize cooperating writers. Strict mode requires those three. Desktop can supply publishArchive to rename a verified stage directly. A host with a text-only process callback can supply replaceWorking. Without replacement the library moves the live archive aside to .old, renames .next to live, verifies and cleans up. A failed install attempts rollback. Preparation preserves a verified predecessor in .bak. Hosts without exclusive create or locking have a check-to-write race. Neither mobile adapter tests nor successful rereads prove physical durability or power-loss safety. Keep independent off-device backups. Do not merge synced manifests.

1. Stop writers. Copy the CSV and every archive candidate elsewhere first. A verified live ZIP is the committed state. A .next image can contain unconfirmed bytes. A .old or .bak may hold the prior generation. Opening never replays an interrupted edit.
2. Inspect candidates with context.inspect(path) in JS or context.inspect_archives(path) in C++. Read or export a revision before changing anything. For a missing or damaged live image, try the backup. After checking the candidate explicitly, call context.recover(path, source, true) to select an archive. Recovery preserves displaced images for review and leaves the working CSV alone.
3. Preview and confirm restore separately. In JS use context.preview(path, id), then preview.restore(true) to reject intervening edits. In C++ use file.read(id), then file.restore(id, true) on the same binding. A restore records a new head. Choose retention of at least two to keep the preceding version.

With the software unavailable, open the ZIP or a copy of the .bak in a normal extractor. Read manifest.tsv and extract the required member to a separate file. For example, on a Unix shell run

```sh
unzip -t Workouts/.history/2027-01.csv.zip
unzip -p Workouts/.history/2027-01.csv.zip revisions/000001.csv > recovered.csv
```

## Offline packages

With Emscripten 6.0.0 and Node 24+ run the following from the repository root.

```sh
emcmake cmake -S . -B build-w -DCMAKE_BUILD_TYPE=Release -DHISTORY_ZIP=ON -DHISTORY_SQLITE=ON -DHISTORY_ZSTD=ON -DSQLITE_OMIT_LOAD_EXTENSION=ON -DHISTORY_TESTS=OFF
cmake --build build-w --target portable catalog --parallel
node package/build.mjs build-w
npm pack ./build-w/zip
npm pack ./build-w/sqlite
```

The two packages contain separate offline workers. Node uses worker_threads and the default filesystem. Blob workers require host permission and a filesystem adapter. The SQLite engine opens a private scratch image for each operation, closes SQLite and publishes the verified bytes back to the host. It cannot coordinate live native connections, uncheckpointed journals or writers bypassing the lock. Never mix concurrent native and JS clients. A lock directory left by process termination requires explicit inspection. Stop all writers, back up the files and check for staged data before removing a stale lock. A synced folder may expose old bytes to other devices. A folder name starting with a dot provides no access control or sync exclusion.

# File saves and portable archives

A file handle binds one spelling and one observed state. The default native build for these calls enables HISTORY_FILESYSTEM, HISTORY_SQLITE and HISTORY_ZSTD. The persistent catalog is HISTORY_HOME/history.db when set. Otherwise it uses %LOCALAPPDATA%/history.cpp/history.db on Windows and $XDG_STATE_HOME/history.cpp/history.db or ~/.local/state/history.cpp/history.db on Unix. A store error fails the operation. The default policy follows verified moves, compares bytes and keeps the last 30 revisions. The SQLite schema and low-level API are unchanged. Existing longer histories can be pruned on opening, so back them up before enabling automatic retention.

## Working files

Open captures existing bytes, including empty files. A missing file receives no blank placeholder. Automatic identical saves skip publication. Deliberate Document::commit calls still append. Bound saves check bytes and native identity again. Use update for a dependent edit. A one-shot save cannot tell what the caller saw before calling it. A transform runs synchronously once. Returning undefined in JS declines an edit. Returning an empty optional in C++ reports Error::declined. Text input must be UTF-8. The host decoder preserves a BOM and rejects invalid sequences. For arbitrary bytes use Uint8Array and update with {binary:true}.

Native calls run inline on the caller's worker with process-wide serialization. A StagedFile plus Write.publish lets an editor reuse its own sibling and atomic replacement. The library reads the proposed file once into memory and rechecks it in chunks. Native built-in publish uses a temporary sibling and exclusive hard-link creation for a new file. The destination volume must support that primitive. Native strict mode fails closed because another process can race an ordinary rename. A working CSV and a history catalog have separate commit points.

SQLite stores a pending revision before replacement. On reopen, a byte-matching pending head at a verified binding becomes an observed external version. Other pending entries remain distinguishable. Ambiguous replacements or moves can require manual relinking. Never replay an edit on a warning. A success with attention means that the working file was published but history needs inspection. For an uncertain error, inspect the document and candidates before retrying. Cancellation before replacement stops the edit. Once publication has succeeded, bookkeeping proceeds even if the signal changes.

## ZIP model

Enable HISTORY_ZIP and link history::zip. This is a per-path snapshot format with no cross-document transaction or shared catalog token. It uses an independent generation per document. It does not implement the atomic Storage::apply interface. Explicit ZIP rejects outer codecs and automatic rename tracking. Keep unique stems within each directory. For a native root pass history::zip(root), or omit the root for a sibling .history directory. JS ZipStorage(root) uses normalized relative paths under one host adapter. Rep Journal maps Journal/Workouts/2027-01.csv to Journal/.history/Workouts/2027-01.zip. Moving the journal moves its archives too. To rename a month outside the app, preserve the original archive separately.

The first line of manifest.tsv gives the format, generation and extension. The remaining table records increasing stable IDs, UTC milliseconds, origin, original byte length, CRC32 and XXH3-128. Each revisions/000001.csv member is independently deflated. Unusable extensions become .bin. No password or encryption is applied. Integrity checks detect damage, not malicious substitution. Keep private archives out of public shares. Limits are 4,096 retained members, 128 MiB per file and archive, and 1 MiB of manifest. Leave enough RAM for whole images and copies. Listing checks headers and the manifest. Verification checks every payload. Pruning copies retained compressed members with miniz and drops old members. A .bak file may retain older data after pruning.

## Host capabilities and recovery

JS needs asynchronous read, write, rename and remove. Only undefined indicates absence. Implement create for exclusive creation, replace for conditional replacement, and lock to serialize cooperating writers. Strict mode requires those three. Desktop can supply publishArchive to rename a verified stage directly. A host with a text-only process callback can supply replaceWorking. Without replacement the library moves the live archive aside to .old, renames .next to live, verifies and cleans up. A failed install attempts rollback. Preparation preserves a verified predecessor in .bak. Hosts without exclusive create or locking have a check-to-write race. Neither mobile adapter tests nor successful rereads prove physical durability or power-loss safety. Keep independent off-device backups. Do not merge synced manifests.

1. Stop writers. Copy the CSV and every archive candidate elsewhere first. A verified live ZIP is the committed state. A .next image can contain unconfirmed bytes. A .old or .bak may hold the prior generation. Opening never replays an interrupted edit.
2. Inspect candidates with context.inspect(path) in JS or context.inspect_archives(path) in C++. Read or export a revision before changing anything. For a missing or damaged live image, try the backup. After checking the candidate explicitly, call context.recover(path, source, true) to select an archive. Recovery preserves displaced images for review and leaves the working CSV alone.
3. Preview and confirm restore separately. In JS use context.preview(path, id), then preview.restore(true) to reject intervening edits. In C++ use file.read(id), then file.restore(id, true) on the same binding. A restore records a new head. Choose retention of at least two to keep the preceding version.

With the software unavailable, open the ZIP or a copy of the .bak in a normal extractor. Read manifest.tsv and extract the required member to a separate file. For example, on a Unix shell run

```sh
unzip -t .history/Workouts/2027-01.zip
unzip -p .history/Workouts/2027-01.zip revisions/000001.csv > recovered.csv
```

## Offline package

With Emscripten 6.0.0 active, from the repository root run

```sh
emcmake cmake -S . -B build-zip -G Ninja -DHISTORY_ZIP=ON -DHISTORY_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build-zip
node package/build.mjs build-zip
```

Install the generated build-zip/package directory locally. The embedded worker includes all executable bytes. Node uses worker_threads. Browsers require Blob workers and WebAssembly. No SQLite, Zstd, IndexedDB or native filesystem is linked in this configuration. An existing IndexedDB demo database remains separate. Export its raw revisions explicitly to migrate data. No automatic migration or history reconciliation is attempted.

On Windows x64 the clean build measured 103,968 raw / 45,540 gzip / 38,665 Brotli bytes for WASM and 38,325 / 10,442 / 9,473 for loader JS. The embedded engine module measured 177,775 / 70,034 / 60,916 including base64 and the bridge. Compression used Node defaults. Recheck after toolchain changes.

For the CMake source SDK run cmake --install build --component sources --prefix sdk. Enable the desired options before including sdk/share/history.cpp/history.cmake. This compiles against consumer targets or the same pinned source dependencies. The SDK does not bundle those dependencies.

# Storage and recovery contract

The [file coordinator and portable archives](portable.md) layer separate working-file publication over this low-level contract. ZIP generations are scoped to one document.

## Sequential reads

`Document::stream(id)` uses the same revision reader as native files. The SQLite and Zstd implementations opt into internal bounded readers. Existing custom storage and codec implementations need no new methods. Memory and third-party stores can use the eager async restore fallback, counted in `fallback_bytes` with `HISTORY_METRICS=ON`. Setup awaits the entire fallback before handing off an owned stream. No asynchronous backend call is needed from a synchronous refill. Browser hosts continue to use the asynchronous package APIs. See [native reads](portable.md#native-reads) for lifetime and validation.

## Writing an adapter

Implement the two virtual methods in [history.hpp](../include/history/history.hpp). See the [delayed forwarding adapter](../tests/core.cpp), [conformance checks](../tests/contract.hpp) and [IndexedDB transaction](../wasm/host.mjs).

* Use one store per user and workspace. A store starts with token zero and no objects. Each read returns the bytes, or nullopt, and the token from the **same** snapshot. A present zero-length string is a valid payload. Keys are case-sensitive.
* Apply consumes an owned batch. Serialize writers, compare the expected token, delete before putting, then advance the token exactly once. No change on conflict, cancellation or failure. Do all this atomically. Never wrap tokens. All payload keys are fresh. The catalog and every changed payload are published together. A reader encountering a new token returns conflict. Retry the entire operation against a fresh catalog. An absent payload at the same token is corruption.
* A task starts immediately and has one consumer. Arguments, shared store and codec stay alive through suspension. Own any state captured by callbacks. Retention and codecs are synchronous, may borrow only during the call and must not reenter a store. Cancellation callbacks must be nonblocking, nonthrowing and safe under a store lock. Check before publication and between prune steps. After commit return success. A caller-provided callback exception or allocation failure can escape the task.
* Implement Codec with a unique nonzero 32-bit code. Supply the same codec when reading. The library supplies reference bytes. Decode must bound output to the declared size. Fingerprints cover the uncompressed result. A Retention predicate receives the original ordered metadata and index, returning true to keep. Never infer ancestry or uniqueness from content or clocks.

## HST1

All integer fields are little-endian 64-bit words. Signed values use two's complement. Strings are a word length followed by raw bytes. Arrays are a word count followed by elements. The `catalog` object contains literal HST1, next allocation ID, document array and the 16-byte canonical XXH3-128 fingerprint of everything preceding it. Seed zero. This detects accidental corruption and provides no authenticity.

Each document holds ID string, last local sequence, active path and identity strings, prior path string array and revision array in observation order. The empty path denotes an unbound history. Logical IDs must be nonempty. Reserve `file/` for generated IDs. ID allocation is store-wide and monotonically increasing. Sequence is per document. Revision fields in order are

1. Revision ID, sequence, captured Unix milliseconds, origin (initial 0, local 1, external 2, restore 3, pending 4), mtime-present flag, observed mtime in host ticks, message string.
2. Fingerprint version 1, raw byte length, 16 canonical XXH3-128 bytes.
3. Reference revision ID or zero, payload ID, encoded length, codec code. Payload key is `p` followed by unsigned decimal payload ID. Code zero is plain, one is checksummed Zstandard. Maximum raw size is 512 MiB. The decoder validates lengths, global IDs, order and one-level references. Unknown catalog versions fail closed. Decoding an unavailable codec returns an error.

A nonzero reference always targets the first independent revision. Prune stages replacements before publishing. It reconstructs dependent survivors sequentially, promotes the first and updates payload references without renumbering. A failed batch preserves the old generation. Budget for the old and new bases, working buffers and **all** staged encoded output. The whole catalog is read and rewritten on each mutation. The resolver builds its head index from persisted size and digest fields in memory. It does no payload reads on misses. This design favors small local catalogs and can conflict across unrelated documents.

## Native operations

Run the entire native operation on an application worker. SQLite runs inline under the connection owner's mutex. It has a 500 ms busy timeout, uses BEGIN IMMEDIATE and FULL synchronous mode, and releases the transaction before returning a task result. The standalone SQLiteCpp 3.4.0 build links SQLite 3.53.4. Runtime versions below 3.51.3 conservatively use DELETE journaling, even with backports. See [SQLite's WAL reset advisory](https://sqlite.org/wal.html#walreset). WAL uses the SQLite default autocheckpoint and may leave -wal and -shm files. Use SQLite backup or close all handles before copying. Deleted pages are reusable. Returning space to disk requires separate database maintenance. Keep live databases outside sync directories. Do not open one store concurrently with different SQLite journal policies.

Observation uses normalized UTF-8 paths, before/after metadata and exact bytes. Only local volumes with reliable identities are suitable for automatic following. Windows uses volume, file index and creation time. POSIX uses device and inode. Neither proves identity after recycling. Change time helps detect unstable reads. A rename requires identity and content evidence, independent of the old timestamp. On network, removable or virtual volumes use suggest mode or a host probe that reports unavailable on access or mount failures. Host probes must report missing only when deletion is certain. No watcher or scan is installed.

Default resolution needs a unique matching head, old-path absence, stable identity, exact decoded bytes and revalidation before conditional publication. Hard links and uncertain observations need review. Trusted rename events and manual review can call relink with the expected old path. Save As uses Follow::separate. Follow::off skips inference at unbound paths. Undo refuses occupied destinations and clears stale identity. known_save refreshes identity after a host replacement. track_replacements explicitly treats an active path as the authority across file ID changes. Leave it off if unrelated files may replace the same path. A host must independently prevent stale writes. No filesystem check and subsequent rename form a single atomic transaction with SQLite.

## Recovery boundaries

Observe initial and external bytes before destructive writes. Stage requested bytes as pending, recheck the source, replace a temporary sibling and finish with known_save. Keep unconfirmed snapshots and report uncertainty after an interruption. Never replay a pending write automatically. A restore that actually replaces a working file is another observed revision. No clock chooses a winner. Local histories cannot recover uncaptured or pruned bytes. Future optional synchronization metadata could carry stable cross-device revision and parent IDs. Such metadata could not restore missing content. This library exchanges neither revisions nor ancestry.

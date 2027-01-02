# Local measurements

See [lazy reads and viewer benchmarks](lazy-reads.md) for opening, listing, first-page latency, memory and full scans.

Windows x64, Core i5-12400 (12 logical CPUs), 32 GiB RAM, MSVC 19.51.36260, Ninja Release /O2 /Ob2 /DNDEBUG. Standalone SQLite 3.53.4, WAL, FULL synchronous. Zstd 1.5.7 default level, checksum on, prefix window sized to raw plus base, LDM explicitly enabled only in the ldm rows.

[Measured CSV](medians.csv) has 100 cases with three fresh-process trials each. Commit and restore are mean milliseconds per operation within a trial. Each column reports the median of its three trial values. Prune drops the oldest revision once. SQLite time is cumulative inline storage-call wall time within a trial, included in operation time. It includes bindings and copies, excludes opening, closing and fixture generation, and is not a physical device timer. Encoded bytes are pre-prune. Database and combined WAL/SHM sizes are post-prune before close. Peak is process working set in bytes, including staged output and verification. The 50 MB 10- and 30-revision trials ran concurrently across modes alongside compilation, so compare latency cautiously.

| Five 50 MB single-cell saves | Commit ms | Restore ms | Prune ms | Encoded MB | Peak MB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Plain | 289.9 | 58.3 | 48 | 250.00 | 107.9 |
| Independent frames | 194.9 | 67.3 | 6 | 10.16 | 111.2 |
| Prefix | 225.8 | 135.2 | 1342 | 9.53 | 216.9 |
| Prefix with LDM | 199.2 | 96.5 | 920 | 2.70 | 220.2 |

For five incompressible 50 MB inputs, prefix with LDM encoded 250.01 MB and peaked at 417.6 MB. For 30 single-cell revisions it encoded 2.84 MB and pruning took 11.73 s under load. **Recommendation** for interactive use is independent frames with explicit retention in batches. For repetitive large tables and tight storage budgets, measure prefix with LDM on representative data and schedule pruning off the UI thread. Avoid reference compression on noisy binary payloads. No automatic retention is installed.

## Reproduction

Build Release with all adapters and `-DHISTORY_BENCH=ON`. Run `python bench/run.py build/measure sample > sample.csv` with the platform executable path. Omit sample for the expensive full matrix. The sample covers 1 MB at 5, 10 and 30 revisions across seven workloads and 50 MB at five revisions for cell and binary. Additional measured rows used three invocations of `measure 50 N cell MODE` per N (10, 30) and mode in separate empty directories. Remaining large cases were not timed. Input uses deterministic decimal rows, edits of the last digit, widening, appended or dropped rows, inserts every ten rows, random value rewrites and MT19937 seed 1234 plus revision index for random data. The harness checks every revision before pruning and every survivor after reopen.

## Native viewer

Run the seed executable from an empty directory, install Playwright Core as for WASM and run `node /path/to/bench/viewer.cjs /path/to/csvzall` there with the enabled build. Chrome 159.0.8154.113, headless 1280 by 720, patched SQLiteCpp 3.3.2. Timings below are single runs. Cold means first dialog after the open observation, with OS caches uncontrolled. A rendered row means populated AG Grid cells plus a frame. Gap is the maximum requestAnimationFrame interval through the switch. Peak covers only the native server.

| History | First list ms | Warm list ms | First row ms | Switch ms | Gap ms | Peak MB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1,000 small revisions | 34 | 33 | 33 | 34 | 49.9 | 14.5 |
| Three 50 MB revisions | 34 | 33 | 317 | 367 | 33.4 | 235.0 |

The delayed A, B, C test injected 350, 200 and 0 ms response delays. C remained visible in both cases. Separate SQLite reopen and verified 50,000,000-byte native rename took 227.5 ms. This includes opening the store and excludes a cold boot or OS cache flush. The grid uses a server-side temporary preview and a 200-row page cache. Server operations serialize with grid requests, so long previews can still delay input.

WASM Release with Emscripten 6.0.0 produced 619,091 bytes of WebAssembly and 39,570 bytes of JS glue. Linear memory was 16,908,288 bytes in Chrome after reload and 48,300,032 bytes in Node after the 20 MB growth test. Linear memory is separate from process RSS and IndexedDB usage.

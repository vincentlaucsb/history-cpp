# Lazy reads on a 30-revision history

Windows x64, Core i5-12400, 32 GiB, MSVC 19.51, CMake 4.3.2, Ninja Release /O2 /Ob2 /DNDEBUG. Each cell shows the old pin `087daf7` followed by the new implementation. Medians of three fresh processes after one warm-up per executable, alternating order, warm OS caches. No physical I/O claim.

The old SDK produced every archive and database. Each revision inserts a 20-byte row below the header and removes the last row. The large CSV is exactly 50,000,000 bytes with 2,499,999 data rows, highly compressible and deliberately repetitive. Read revision 14. SQLite uses independent or first-revision prefix Zstd compression. ZIP uses independent DEFLATE members. Old retrieval materializes `read(id)` and moves the string into an input stream. Both versions use the same pinned csv-parser and synchronous 512 KiB window.

| Native operation, ms unless specified | ZIP | SQLite independent | SQLite reference |
| --- | ---: | ---: | ---: |
| Known open | 3506 → 0.51 | 226 → 3.57 | 219 → 1.99 |
| List after open | 0.08 → 0.95 | 0.066 → 0.061 | 0.063 → 0.057 |
| Retrieval setup | 114.50 → 0.41 | 35.66 → 0.15 | 56.84 → 37.71 |
| First byte including setup | 114.54 → 0.65 | 35.69 → 0.34 | 56.89 → 37.88 |
| Drop after one byte | 1.60 → 0.02 | 2.11 → 0.06 | 1.62 → 2.52 |
| Parser constructed including setup | 109.00 → 3.32 | 38.97 → 2.50 | 58.97 → 35.85 |
| First 200 rows including setup | 110.20 → 4.85 | 40.81 → 4.71 | 60.32 → 37.29 |
| Complete 64 KiB scan | 107.37 → 95.67 | 41.29 → 22.85 | 58.73 → 60.58 |
| Throughput, decimal MB/s | 466 → 523 | 1211 → 2188 | 851 → 825 |
| Peak working set through page, decimal MB | 112 → 7.9 | 109 → 9.4 | 156 → 59.5 |
| Peak through scan, decimal MB | 112 → 7.9 | 109 → 9.4 | 156 → 106 |
| Small 6,000-byte open | 2.35 → 0.47 | 3.33 → 2.90 | 3.30 → 1.73 |
| Small first 200 rows | 0.17 → 0.82 | 0.18 → 0.21 | 0.20 → 0.24 |
| One-shot overwrite of 11-byte file | 22.89 → 25.10 | 100.45 → 100.63 | 100.22 → 99.79 |

Setup/byte, parser/page, and full scan each start a separate retrieval. Timings fluctuate. The reference path trades full-scan throughput for streaming. Small ZIP retrieval and listing pay directory work previously charged to open. Save still reads and verifies the predecessor. The one-shot control checks that the old contents remain retrievable. Explicit capture and recovery are separate from opening.

## Logical work

| 50 MB fixture | ZIP | Independent | Reference |
| --- | ---: | ---: | ---: |
| Open metadata probes | 5 → 2 | 6 → 3 | 6 → 3 |
| Open source bytes | 50,000,000 → 0 | 150,000,000 → 0 | 150,000,000 → 0 |
| Open archive or BLOB bytes | 3,645,307 → 0 | 4,722 → 0 | 9,343 → 0 |
| Open payloads verified | 31 → 0 | 1 → 0 | 2 → 0 |
| Open decoded bytes | 1,550,000,000 → 0 | 50,000,000 → 0 | 100,000,000 → 0 |
| List archive or BLOB bytes | 0 → 9,280 | 0 → 0 | 0 → 0 |
| Page archive or BLOB bytes | 0 → 74,846 | 4,678 → 4,678 | 9,307 → 9,307 |
| Page entries opened | 1 → 1 | 1 → 1 | 2 → 2 |
| Page decoded bytes | 50,000,000 → 589,824 | 50,000,000 → 589,824 | 100,000,000 → 50,589,824 |
| Page full verifications | 1 → 0 | 1 → 0 | 2 → 1 |

Counters measure calls at native read boundaries and output delivered by decoders. They exclude internal codec block buffering, SQLite page-cache traffic, catalog bytes and memory copies inside the parser. Old ZIP open kept the image and verified all members plus the head. Old SQLite observed the source at binding, tracking and revalidation, then compared the latest bytes. New list does zero historical CSV decoding. ZIP tail/index reads can overlap member data. Compressed SQL payloads in this fixture fit entirely in one BLOB block. The selected revision supplies 65,536 decoded bytes for one byte, 524,288 at parser construction and 589,824 through row 200. The 1 MiB test ceiling allows two parser windows. Dropping the prefix consumed zero further bytes. Full scans verify all selected bytes. Reference setup additionally verifies 50,000,000 base bytes. Zstd context high-water sizes at first page were 2,586,400 and 52,840,792 bytes respectively, including window allocation. Allocation and resident memory differ.

Fresh open on the 11-byte control read zero source bytes for each new backend, down from 11 for ZIP and 33 for SQLite. The 512 MiB + 1 byte resize test checks prefix streaming and rejects eager access. Allocation of sparse extents depends on the filesystem. A delayed custom store exercises the measured eager fallback. Native prefix and full scans create no spool.

## Viewer

Chrome with Playwright Core, 1280 × 720, history enabled, per-folder store. Same fixture generator and pinned parser `49b52ebaa54dd28beb6bcc07a7537a7387ab0d6f`. The baseline was csvzall `e76d0a7`. Startup runs from process launch to a grid cell containing the expected value and two animation frames. Preview runs from clicking revision 14 to the corresponding populated cell and two frames. Alternating runs with the same cache policy as above.

| Median, ms | Independent | Reference |
| --- | ---: | ---: |
| Live grid startup | 248 → 282 | 278 → 254 |
| Populated historical grid | 367 → 91 | 361 → 132 |

The disabled build started in 258 ms. Startup moved in both directions in this small sample. The live indexed reader is unchanged. Recovery-point capture follows initial rendering. The old preview left a new 50,000,000-byte scratch CSV per process when forcibly stopped. The new preview wrote zero scratch bytes. Its first page returned 200 rows with unknown total, zero working bytes and the decoded counts above. The separate verified export spools the complete 50 MB. Browser tests also compare the exported bytes, the live file and the database after jumps, replay and rapid switching. The 50 MB save/restore smoke test still materializes writes and peaked at 346 MB with history enabled.

## Reproduce

Run from the history.cpp root with Git, CMake, Ninja, Python 3 and a C++23 toolchain. Use an empty output folder. The baseline script modifies only a disposable export.

```sh
mkdir -p build/legacy
git archive 087daf7 | tar -x -C build/legacy
python bench/lazy/baseline.py build/legacy
cmake -S bench/lazy -B build/before -G Ninja -DCMAKE_BUILD_TYPE=Release -DOLD_PIN=ON -DHISTORY_SOURCE="$PWD/build/legacy"
cmake -S bench/lazy -B build/after -G Ninja -DCMAKE_BUILD_TYPE=Release -DHISTORY_SOURCE="$PWD"
cmake --build build/before --target measure --parallel 4
cmake --build build/after --target measure --parallel 4
python bench/lazy/run.py build/before/measure build/after/measure build/lazy-report
```

On Windows append `.exe` to the two measure paths. The runner writes raw counters and medians. For the browser test, generate a fresh fixture in an empty directory with `measure db 2500000` or `measure ref 2500000` using the baseline executable. Keep its absolute path unchanged. From the csvzall checkout with playwright-core installed, run `node tests/history_stream.cjs <new-exe> <absolute-large.csv>` and append `paired <old-exe>` for timing. Enable `HISTORY_METRICS` for page counters. Use a disposable fixture because the old viewer leaves temporary files.

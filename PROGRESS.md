# Local history run
- [x] Baselines 49e5abd history-cpp (private), aaf57b2 csvzall codex/indexed-file-editor. Windows x64 i5-12400, VS18 MSVC 19.51.36260, CMake 4.3.2, Ninja, emcc 6.0.0, Node 25.9.
- [x] Read root and test guidance. Native server.cpp → model wrappers → viewer_core/indexed_csv.cpp save → write_save_file → commit_save_file. Early WASM return. Preset compiler missing, fresh Release Ninja builds.
- [x] README commands, all adapters, 5/5 CTests. Includes genuine suspension, interrupted write, rollback and 50 MB binary. Standalone core consumer printed 185. See docs/measurements.md for commands, 100 benchmark cases and viewer timings.
- [x] csvzall baseline and disabled tests 246/248. Enabled 248/250. Same two test_heatmap.cpp failures at 482 and 537–540. Five other CTest targets passed. Both history tests passed. Native viewer Chrome preview, compare, export and restore exercised. csvzall_viewer_wasm built, npm test 59/59.
- [x] wasm/README.md commands plus native exchange. Node delayed vault and worker IndexedDB in Chrome passed.
- [ ] External validation pending. Private remote unavailable to ordinary csvzall CI checkout. Local integration patch only. No PR, push, merge or release. Linux/macOS, Safari/Firefox, mobile, real sync, OS power loss and the remaining 50 MB matrix untested. The enabled app opts in at build time and through a workspace-specific directory. A stable read cannot guarantee a sync client has finished a paused write. Restore and save still have a final filesystem race. No production-readiness claim.

## Portable saves

The native and TypeScript fixtures in tests/public exercise the file API. The Windows MSVC build passed core-only, SQLite/Zstd, ZIP-only, combined and installed-source builds. Node, offline Chrome and standard-library ZIP extraction passed. See docs/portable.md for limits. Physical mobile, live synchronization, power failure and other operating systems remain unverified locally.

# Dependencies

The upstream files at the pinned revisions carry the full notices. Preserve them with distributions. The repository's original LICENSE is unchanged.

| Library | Pin | Terms |
| --- | --- | --- |
| [Microsoft cpp-async](https://github.com/microsoft/cpp-async/tree/c00730cbc5687cc287357b18c7d28c69b3bcc74f) | c00730cbc5687cc287357b18c7d28c69b3bcc74f | MIT |
| [Yann Collet xxHash](https://github.com/Cyan4973/xxHash/tree/e626a72bc2321cd320e953a0ccf1584cad60f363) | 0.8.3 | BSD-2-Clause library |
| [Sébastien Rombauts SQLiteCpp](https://github.com/SRombauts/SQLiteCpp/tree/df0a28ca9733f687ab7ce77f070c0df84368a45e) | 3.4.0 | MIT, bundled SQLite public domain |
| [Meta Zstandard](https://github.com/facebook/zstd/tree/f8745da6ff1ad1e7bab384bd1f9d742439278e99) | 1.5.7 | BSD option, library sources only |
| [miniz](https://github.com/richgel999/miniz/tree/77d0dce8627735138c51770d1799a1ef48f2117d) | 77d0dce8627735138c51770d1799a1ef48f2117d | MIT, optional ZIP only |

miniz supports heap-backed archives on native and WASM, copying compressed members and ordinary DEFLATE extraction. The portable package includes its license, cpp-async, xxHash and the project license. See [package cost](docs/portable.md).

CMake prefers existing compatible targets. The optional browser tests use Playwright Core (Microsoft, Apache-2.0). Emscripten is a build tool with its own runtime notices.

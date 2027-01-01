# Worker example

Activate emsdk 6.0.0 and use a shell with Ninja and Node. From the repository root run

```sh
emcmake cmake -S . -B build-w -G Ninja -DCMAKE_BUILD_TYPE=Release -DHISTORY_TESTS=OFF -DHISTORY_ZSTD=ON
cmake --build build-w --parallel
node wasm/node.mjs build-w/vault.mjs
# Optionally append the native exchange executable to exercise a two-way store exchange.
npm install --no-save --package-lock=false playwright-core@1.66.1
node wasm/browser.mjs build-w
```

The browser smoke test uses local Chrome and an ephemeral origin. To run the page manually, serve index.html, worker.mjs, host.mjs, vault.mjs and vault.wasm together on localhost. Use the same origin after reload. Call `await run('commit',new Uint8Array([0,255]))`, `await run('list')`, `await run('restore',id)` and `await run('prune',1)`. IDs are strings. Inspect error fields. Everything belongs to the logical ID workouts. No JS types occur in core. No pthreads, Asyncify or JSPI are required.

Host calls must resolve through the envelope. Each IndexedDB transaction resolves only after completion. A readwrite transaction serializes the token comparison and updates. Memory views are copied before suspension. The worker handles CPU work. Cancellation is cooperative before publishing. Abandoning a Promise cannot roll back a transaction. A separate host must explicitly confirm recovery and perform exclusive creation. The Node fixture simulates that boundary. Browser quota, eviction, private browsing and tab shutdown can affect persistence.

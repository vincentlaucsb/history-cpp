import { mkdir, copyFile, readFile, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
const dir = resolve(process.argv[2]),
  dest = dir + '/package';
await mkdir(dest, { recursive: true });
const wasm = await readFile(dir + '/portable.wasm'),
  loader = await readFile(dir + '/portable.js', 'utf8');
// Disable even unreachable loader fallbacks. All executable bytes ship here.
const offline = loader
  .replaceAll('fetch(', 'offline(')
  .replaceAll('new XMLHttpRequest', 'offline()');
const worker =
  'function offline(){throw Error("Embedded WASM required");}\n' +
  offline +
  '\n' +
  (await readFile('package/worker.js', 'utf8')).replace('BASE64_PAYLOAD', wasm.toString('base64'));
const hash = createHash('sha256').update(wasm).digest('hex');
const rev = execFileSync('git', ['rev-parse', 'HEAD'], { encoding: 'utf8' }).trim();
await writeFile(dest + '/engine.mjs', 'export const source = ' + JSON.stringify(worker) + ';\n');
await writeFile(
  dest + '/package.json',
  JSON.stringify(
    {
      name: 'history-cpp',
      version: '0.0.0',
      private: true,
      type: 'module',
      exports: { '.': { types: './index.d.mts', import: './index.mjs' } },
      revision: rev,
      wasmSHA256: hash,
    },
    null,
    2,
  ) + '\n',
);
for (const name of ['index.mjs', 'index.d.mts', 'runtime.mjs'])
  await copyFile('package/' + name, dest + '/' + name);
let notices = '';
for (const p of ['LICENSE', 'build-license-miniz', 'build-license-async', 'build-license-xxh']) {
  const file = p === 'LICENSE' ? p : dir + '/notices/' + p.replace('build-license-', '');
  notices += (await readFile(file, 'utf8')) + '\n';
}
await writeFile(dest + '/LICENSE', notices);
console.log({ rev, hash, bytes: wasm.length, loader: loader.length });

import { mkdir, copyFile, readFile, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { stripTypeScriptTypes } from 'node:module';
const dir = resolve(process.argv[2]);
for (const backend of process.argv.slice(3).length ? process.argv.slice(3) : ['zip', 'sqlite']) {
  if (!['zip', 'sqlite'].includes(backend)) throw Error('Unknown backend');
  const catalog = backend === 'sqlite',
    base = catalog ? '/catalog' : '/portable';
  const dest = dir + '/' + backend;
  await mkdir(dest, { recursive: true });
  const wasm = await readFile(dir + base + '.wasm'),
    loader = await readFile(dir + base + '.js', 'utf8');
  // Disable even unreachable loader fallbacks. All executable bytes ship here.
  const offline = loader
    .replaceAll('fetch(', 'offline(')
    .replaceAll('new XMLHttpRequest', 'offline()');
  const worker =
    'function offline(){throw Error("Embedded WASM required");}\n' +
    offline +
    '\n' +
    (await readFile('package/worker.js', 'utf8'))
      .replace('createZIP', catalog ? 'createCatalog' : 'createZIP')
      .replace('BASE64_PAYLOAD', wasm.toString('base64'));
  const hash = createHash('sha256').update(wasm).digest('hex');
  const rev = execFileSync('git', ['rev-parse', 'HEAD'], { encoding: 'utf8' }).trim();
  await writeFile(
    dest + '/engine.mjs',
    'export const catalog = ' +
      catalog +
      ';\nexport const source = ' +
      JSON.stringify(worker) +
      ';\n',
  );
  await writeFile(
    dest + '/package.json',
    JSON.stringify(
      {
        name: '@revision-history/' + backend,
        version: '0.1.0',
        description:
          'Local file revision history with ' +
          (catalog ? 'SQLite and Zstandard' : 'portable ZIP archives'),
        license: 'MIT',
        repository: { type: 'git', url: 'git+https://github.com/vincentlaucsb/history-cpp.git' },
        engines: { node: '>=22.18.0' },
        files: [
          'index.mjs',
          'index.d.mts',
          'coordinator.mjs',
          'host.mjs',
          'runtime.mjs',
          'engine.mjs',
        ],
        publishConfig: { access: 'public' },
        type: 'module',
        exports: { '.': { types: './index.d.mts', import: './index.mjs' } },
        revision: rev,
        wasmSHA256: hash,
      },
      null,
      2,
    ) + '\n',
  );
  const facade = stripTypeScriptTypes(await readFile('package/index.ts', 'utf8'));
  await writeFile(dest + '/index.mjs', facade);
  let types = await readFile('package/index.d.mts', 'utf8');
  if (catalog)
    types = types
      .replace(
        'importArchive(path: string, source: string',
        'relink(previous: string, path: string',
      )
      .replace('directory?:', 'database?:')
      .replace('trackRenames?: false', 'trackRenames?: boolean');
  await writeFile(dest + '/index.d.mts', types);
  await copyFile('package/' + backend + '/README.md', dest + '/README.md');
  for (const name of ['coordinator.mjs', 'host.mjs', 'runtime.mjs'])
    await copyFile('package/' + name, dest + '/' + name);
  let notices = '';
  for (const p of [
    'LICENSE',
    ...(catalog ? ['build-license-sqlitecpp', 'build-license-zstandard'] : ['build-license-miniz']),
    'build-license-async',
    'build-license-xxh',
  ]) {
    const file = p === 'LICENSE' ? p : dir + '/notices/' + p.replace('build-license-', '');
    notices += (await readFile(file, 'utf8')) + '\n';
  }
  await writeFile(dest + '/LICENSE', notices);
  console.log({ backend, rev, hash, bytes: wasm.length, loader: loader.length });
}

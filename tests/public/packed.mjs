import { mkdtempSync, mkdirSync, readFileSync, writeFileSync, copyFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { execFileSync, execFile } from 'node:child_process';
import { createRequire } from 'node:module';
import assert from 'node:assert/strict';

const build = resolve(process.argv[2]),
  native = resolve(process.argv[3]);
const root = mkdtempSync(join(tmpdir(), 'history-contract-'));
const run = (cwd, exe, args = []) =>
  execFileSync(exe, args, {
    cwd,
    windowsHide: true,
    encoding: 'utf8',
    stdio: ['ignore', 'pipe', 'inherit'],
  });
const npm = (cwd, ...args) =>
  run(
    cwd,
    process.platform === 'win32' ? 'cmd.exe' : 'npm',
    process.platform === 'win32'
      ? ['/d', '/c', 'npm.cmd', ...args.map((x) => x.replaceAll('\\', '/'))]
      : args,
  );
console.log(root);
mkdirSync(join(root, 'processes'));
const writers = ['processes/a.csv', 'processes/b.csv'];
await Promise.all(
  writers.map(
    (file) =>
      new Promise((ok, fail) =>
        execFile(native, ['write', file], { cwd: root, windowsHide: true }, (err) =>
          err ? fail(err) : ok(),
        ),
      ),
  ),
);
for (const file of writers) run(root, native, ['check', file]);
for (const b of ['zip', 'sqlite']) {
  const cwd = join(root, b);
  mkdirSync(cwd);
  for (const file of ['package.json', 'disk.ts', 'matrix.mjs', 'package.mjs'])
    copyFileSync('tests/public/' + file, join(cwd, file));
  const source = readFileSync('tests/public/consumer.ts', 'utf8').replaceAll(
    '@revision-history/zip',
    '@revision-history/' + b,
  );
  const snippets = [
    ...readFileSync('package/' + b + '/README.md', 'utf8').matchAll(
      /```ts\r?\n([\s\S]*?)\r?\n```/g,
    ),
  ];
  assert.equal(snippets.length, 4);
  for (const [, text] of snippets)
    assert(source.replaceAll('\r', '').includes(text.replaceAll('\r', '')), 'README calls changed');
  writeFileSync(join(cwd, 'consumer.ts'), source);
  const [pkg] = JSON.parse(npm(cwd, 'pack', '--ignore-scripts', '--json', join(build, b)));
  console.log(pkg.name, pkg.size, pkg.unpackedSize);
  assert.equal(pkg.name, '@revision-history/' + b);
  assert.equal(pkg.entryCount, 9);
  npm(
    cwd,
    'install',
    '--no-save',
    '--no-audit',
    '--ignore-scripts',
    '--no-fund',
    './' + pkg.filename,
    'typescript@5.9.3',
    '@types/node@24',
  );
  const entry = createRequire(join(cwd, 'package.json')).resolve('typescript/bin/tsc');
  run(cwd, process.execPath, [
    entry,
    '--strict',
    '--noEmit',
    '--allowImportingTsExtensions',
    '--module',
    'nodenext',
    '--target',
    'es2022',
    'consumer.ts',
  ]);
  run(cwd, process.execPath, ['consumer.ts']);
  run(cwd, process.execPath, ['matrix.mjs', b]);
  if (b === 'zip') {
    run(cwd, native);
    const log = run(cwd, process.execPath, ['package.mjs']);
    console.log(log);
    run(cwd, process.platform === 'win32' ? 'python' : 'python3', [
      resolve('tests/public/unzip.py'),
      log.match(/independent check (.+)/)[1].trim(),
    ]);
    console.log(
      run(process.cwd(), process.execPath, [
        'tests/public/browser.mjs',
        join(cwd, 'node_modules', pkg.name),
      ]),
    );
  }
}
const cross = join(root, 'cross');
mkdirSync(cross);
run(cross, native);
for (const b of ['zip', 'sqlite'])
  run(join(cross, 'fixture'), process.execPath, [join(root, b, 'matrix.mjs'), b, 'exchange']);
run(cross, native);
for (const b of ['zip', 'sqlite'])
  run(join(cross, 'fixture'), process.execPath, [join(root, b, 'matrix.mjs'), b, 'verify']);
console.log('Installed package contracts and two-way exchange passed');

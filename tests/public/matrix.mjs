import assert from 'node:assert/strict';
import { readFile, writeFile, stat, copyFile, rename } from 'node:fs/promises';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
const [, , kind, action, arg] = process.argv;
const { Context, save, open, keepLast } = await import('@revision-history/' + kind);
const db = kind === 'sqlite';
const decode = (bytes) => new TextDecoder().decode(bytes);
const input = new Uint8Array([120, 0, 255]);
if (action === 'writer') {
  await save(arg, arg);
} else if (action === 'exchange') {
  const native = await open('workouts.csv');
  const first = (await native.list())[0];
  assert.equal(first.id, db ? 2 : 1);
  assert.equal(decode(await native.restore(first.id)), '1850');
  await save(kind + '.csv', input);
  await save(kind + '.csv', 'node');
  await writeFile(kind + '.id', String((await (await open(kind + '.csv')).list())[0].id));
} else if (action === 'verify') {
  const doc = await open(kind + '.csv'),
    rows = await doc.list();
  assert.equal(rows.length, 3);
  assert.equal(String(rows[0].id), await readFile(kind + '.id', 'utf8'));
  assert.deepEqual(await doc.restore(rows[0].id), input);
  assert.equal(decode(await doc.read(rows.at(-1).id)), 'cpp');
} else {
  const ctx = new Context();
  // The archive published during predecessor capture can include a new file identity.
  const path = 'preexisting.csv';
  await writeFile(path, 'before');
  await ctx.save(path, 'after');
  await writeFile(path, 'external');
  await ctx.save(path, 'saved');
  const existing = await ctx.open(path);
  const versions = await existing.list();
  assert.deepEqual(
    await Promise.all(versions.map(async ({ id }) => decode(await existing.read(id)))),
    ['before', 'after', 'external', 'saved'],
  );
  const files = [
    'Documents/workouts.csv',
    'Documents/expenses.csv',
    'Documents/expenses.json',
    'Projects/cabinet.csv',
    'Projects/workouts.csv',
  ];
  for (const file of files) {
    await ctx.save(file, file);
    const [parent, name] = file.split('/');
    const raw = await readFile(parent + '/.history/' + (db ? 'history.db' : name + '.zip'));
    assert.equal(raw.subarray(0, 2).toString(), db ? 'SQ' : 'PK');
  }
  for (const file of files) {
    const doc = await ctx.open(file);
    assert.equal(decode(await doc.restore((await doc.list())[0].id)), file);
  }
  const alt = new Context(db ? { database: 'Special/db.sqlite' } : { directory: 'Special' });
  await alt.save('Projects/custom.csv', 'test');
  await stat(db ? 'Special/db.sqlite' : 'Projects/Special/custom.csv.zip');
  await alt.dispose();
  const short = new Context({ retention: keepLast(1) });
  await Promise.all([short.save('one/a', 'a'), ctx.save('one/b', 'b')]);
  await short.save('one/a', 'c');
  assert.equal((await short.list('one/a')).length, 1);
  await short.dispose();
  await Promise.all([save('default/a', 'a'), save('default/a', 'b')]);
  assert.equal((await (await open('default/a')).list()).length, 2);
  const worker = (path) =>
    new Promise((resolve, reject) => {
      const child = spawn(
        process.execPath,
        [fileURLToPath(import.meta.url), kind, 'writer', path],
        { stdio: 'inherit', windowsHide: true },
      );
      child.once('error', reject);
      child.once('exit', (code) => (code === 0 ? resolve() : reject(Error('writer failed'))));
    });
  const writers = ['multi/a', 'multi/b'];
  await Promise.all(writers.map(worker));
  for (const name of writers) assert.equal((await ctx.list(name)).length, 1);
  if (db) {
    await ctx.save('rename/old.csv', '185');
    await ctx.save('rename/old.csv', '1850');
    await rename('rename/old.csv', 'rename/new.csv');
    assert.equal((await (await ctx.open('rename/new.csv')).list()).length, 2);
  }
  const stale = await ctx.open(files[0]);
  await writeFile(files[0], 'other');
  await assert.rejects(stale.save('lost'), { code: 'conflict' });
  await assert.rejects(ctx.save('Documents/.history/history.db', 'bad'));
  if (!db) {
    await copyFile('Documents/.history/workouts.csv.zip', 'legacy.zip');
    await ctx.importArchive('recovered.csv', 'legacy.zip', true);
    assert.equal(decode(await ctx.read('recovered.csv', 1)), files[0]);
    await assert.rejects(ctx.importArchive('recovered.csv', 'legacy.zip', true));
    await stat('legacy.zip');
  }
  await ctx.dispose();
}

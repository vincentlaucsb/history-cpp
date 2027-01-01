// Run in the external consumer's working directory, after native_api.
import assert from 'node:assert/strict';
import { readFile, writeFile, mkdir, rename, unlink, mkdtemp } from 'node:fs/promises';
import { spawn } from 'node:child_process';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { HistoryContext, ZipStorage } from 'history-cpp';

const file = 'Workouts/2027-01.csv',
  storage = new ZipStorage(),
  zip = storage.path(file);
const bytes = (s) => new TextEncoder().encode(s);
const read = async (p) => {
  try {
    return new Uint8Array(await readFile(p));
  } catch (e) {
    if (e.code !== 'ENOENT') throw e;
  }
};
const disk = {
  read,
  async write(p, b) {
    await mkdir(dirname(p), { recursive: true });
    await writeFile(p, b);
  },
  async rename(a, b) {
    if (await read(b)) throw Error('refuse overwrite');
    await rename(a, b);
  },
  remove: unlink,
};
const make = (filesystem = disk) => new HistoryContext({ filesystem, storage, retention: 3 });
if (process.argv[2] === 'interrupt') {
  const ctx = make({
    ...disk,
    async rename(a, b) {
      if (b === zip) {
        process.send('staged');
        await new Promise(() => {});
      }
      return disk.rename(a, b);
    },
  });
  const hold = setInterval(() => {}, 1000);
  await ctx.save(file, '1850');
  clearInterval(hold);
  process.exit(1);
}
const native = 'fixture/workouts.csv';
if (await read(native)) {
  const ctx = new HistoryContext({ filesystem: disk, storage: new ZipStorage('fixture') });
  assert.deepEqual(await ctx.read(native, 1), bytes('1850'));
  await ctx.save(native, 'native → wasm');
  await ctx.restore(native, 1, true);
  assert.deepEqual(await read(native), bytes('1850'));
  await ctx.dispose();
}
const work = await mkdtemp(join(tmpdir(), 'portable-history-'));
process.chdir(work);
const ctx = make();
const start = bytes('\uFEFFweight\r\n185\0');
await ctx.save(file, start);
const [a, b] = await Promise.all([ctx.open(file), ctx.open(file)]);
await a.save('1850');
await assert.rejects(b.save('200'), { code: 'conflict' });
await assert.rejects(
  ctx.update(file, () => {
    throw Error('decline');
  }),
  /decline/,
);
await assert.rejects(
  ctx.update(file, async () => ''),
  /synchronous/,
);
const controller = new AbortController();
controller.abort();
await assert.rejects(ctx.save(file, '200', { signal: controller.signal }), { code: 'cancelled' });
assert.equal((await ctx.save(file, '1850')).saved, false);
await ctx.restore(file, 1, true);
assert.deepEqual(await read(file), start);
const binary = new Uint8Array([0, 255, 128, 0]);
await ctx.save(file, binary);
assert.equal(binary.byteLength, 4);
await assert.rejects(
  ctx.update(file, () => ''),
  TypeError,
);
await ctx.update(file, (b) => b, { binary: true });
const rows = await ctx.list(file);
assert.deepEqual(
  rows.map((r) => r.id),
  [2, 3, 4],
);
await writeFile('expected.json', JSON.stringify([[...bytes('1850')], [...start], [...binary]]));
console.log('independent check', work);
await ctx.dispose();
await assert.rejects(ctx.open(file), /disposed/);

for (const mode of [
  'full',
  'denied',
  'ack',
  'cleanup',
  'rollback',
  'failed rollback',
  'stale',
  'late cancel',
]) {
  process.chdir(await mkdtemp(join(tmpdir(), 'fault-')));
  const stop = new AbortController();
  let inject = false,
    runs = 0;
  const host = {
    ...disk,
    async read(p) {
      await Promise.resolve();
      return read(p);
    },
    async write(p, b) {
      if (inject && mode === 'denied' && p === file) throw Error('EACCES');
      if (inject && mode === 'full' && p === zip + '.next') throw Error('ENOSPC');
      await disk.write(p, b);
      if (inject && mode === 'stale' && p === zip + '.next') await writeFile(file, 'other');
      if (inject && mode === 'ack' && p === file) throw Error('ack lost');
      if (inject && mode === 'late cancel' && p === file) stop.abort();
    },
    async rename(a, b) {
      if (
        inject &&
        mode.endsWith('rollback') &&
        b === zip &&
        (a === zip + '.next' || mode === 'failed rollback')
      )
        throw Error('rename');
      await disk.rename(a, b);
    },
    async remove(p) {
      if (inject && mode === 'cleanup') throw Error('cleanup');
      await unlink(p);
    },
  };
  const h = make(host);
  await h.save(file, '185');
  inject = true;
  const attempt = h.update(
    file,
    (s) => {
      runs++;
      return s + '0';
    },
    { signal: stop.signal },
  );
  if (['full', 'denied', 'stale'].includes(mode)) {
    await assert.rejects(attempt);
    assert.deepEqual(await read(file), bytes(mode === 'stale' ? 'other' : '185'));
  } else {
    const result = await attempt;
    assert(result.saved);
    assert.equal(!!result.attention, mode.endsWith('rollback') || mode === 'cleanup');
    assert.deepEqual(await read(file), bytes('1850'));
  }
  assert.equal(runs, 1);
  assert((await h.inspect(file)).some((x) => x.valid));
  await h.dispose();
}
process.chdir(await mkdtemp(join(tmpdir(), 'kill-')));
const base = make();
await base.save(file, '185');
await base.dispose();
const child = spawn(process.execPath, [fileURLToPath(import.meta.url), 'interrupt'], {
  stdio: ['ignore', 'inherit', 'inherit', 'ipc'],
  windowsHide: true,
});
await new Promise((resolve, reject) => {
  const timeout = setTimeout(() => {
    child.kill();
    reject(Error('interruption missed'));
  }, 15000);
  child.once('message', () => {
    clearTimeout(timeout);
    child.kill('SIGKILL');
  });
  child.once('exit', resolve);
});
const recovered = make();
await assert.rejects(recovered.open(file), { code: 'review' });
assert.deepEqual(await recovered.read(file, 1, 'previous'), bytes('185'));
assert.deepEqual(await recovered.read(file, 2, 'staged'), bytes('1850'));
await recovered.recover(file, 'previous', true);
assert.deepEqual(await read(file), bytes('1850'));
await recovered.open(file);
await writeFile(zip, 'corrupt');
await assert.rejects(recovered.open(file));
assert.deepEqual(await recovered.read(file, 1, 'backup'), bytes('185'));
await recovered.recover(file, 'backup', true);
await writeFile(zip + '.bak', 'corrupt');
await recovered.open(file);
await recovered.save(file, '200');
assert((await recovered.inspect(file)).every((x) => x.valid));
await recovered.engine.worker.terminate();
await assert.rejects(recovered.open(file));
console.log('faults, restart, raw binary, termination and confirmed recovery passed');
